// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/env_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/environment.h"
#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversion_utils.h"
#include "base/threading/scoped_blocking_call.h"
#include "build/build_config.h"
#include "chrome/browser/magican/runtime/connect_route_env.h"
#include "chrome/browser/magican/runtime/env_file_internal.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/runtime/setup_plan.h"
#include "crypto/hash.h"
#include "crypto/hmac.h"
#include "crypto/random.h"
#include "third_party/icu/source/common/unicode/uchar.h"

namespace magican::runtime {
namespace {

// ADDED_BY_MARKER (env_file.rs:8).
constexpr char kAddedByMarker[] = "# Added by Magican Desktop";

// value_preview's mask (env_file.rs:396): four U+2022 BULLETs, in UTF-8.
// The whole preview of a secret, whatever its size.
constexpr char kSecretMask[] =
    "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2";

// The server setup's keys (IsServerSetupEnvKey): the Cloudflare API,
// tunnel connector and Access credentials, and the tunnel and connect-route
// settings (magician_data_v3/.env.example:64,191-322,569-570). The client
// never holds Cloudflare API or connector tokens (C1, 2 Dec 16:40). CF_
// covers the Access keys and the short aliases, CF_API_TOKEN (read in place
// of CLOUDFLARE_API_TOKEN, connect_route.rs:130) and CF_ACCOUNT_ID. ASCII
// case is ignored, which only ever withholds more.
constexpr auto kServerSetupKeyPrefixes = std::to_array<std::string_view>({
    "CLOUDFLARE_",
    "CLOUDFLARED_",
    "CF_",
    "MAGICIAN_CF_",
    "MAGICIAN_TUNNEL_",
    "MAGICIAN_CONNECT_",
});

// The tunnel and connect-route host settings with no common prefix
// (P4-setup-split, C1 3 Dec 00:10): the iOS, webhook and UI hosts, the
// mobile public origin, the UI's Access allowlist and the Funnel switch.
// Exact names, ASCII case ignored: a prefix such as MAGICIAN_UI_ would
// withhold unrelated keys.
constexpr auto kServerSetupKeys = std::to_array<std::string_view>({
    "MAGICIAN_IOS_HOST",
    "MAGICIAN_WEBHOOK_HOST",
    "MAGICIAN_UI_HOST",
    "MAGICIAN_MOBILE_PUBLIC_ORIGIN",
    "MAGICIAN_UI_ACCESS_EMAILS",
    "MAGICIAN_ENABLE_FUNNEL",
});

// SaveEnvValue's answer for a key the editor does not edit.
constexpr char kKeyNotEditableText[] = "This key cannot be edited here.";

// SaveEnvValue's answer for a value it does not write (IsSavableEnvValue).
constexpr char kValueNotSavableText[] = "This value cannot be saved here.";

// Tauri reads the whole file; the browser stops at 1 MiB, and so never
// writes more (SaveEnvValue).
constexpr size_t kMaxEnvFileBytes = 1024 * 1024;

struct KnownEnvKey {
  std::string_view key;
  std::string_view label;
  std::string_view category;
  std::string_view description;
  bool secret;
};

// known_env_keys (env_file.rs:458-801), in Tauri's order, which ranks the
// snapshot (known_rank, env_file.rs:427-429). Every one requires a restart.
constexpr auto kKnownEnvKeys = std::to_array<KnownEnvKey>({
    {"OPENAI_API_KEY", "OpenAI API Key", "Provider Keys",
     "Used by OpenAI chat, realtime, STT, TTS, and analysis profiles.", true},
    {"ANTHROPIC_API_KEY", "Anthropic API Key", "Provider Keys",
     "Used by Anthropic Claude profiles and Claude-backed skills.", true},
    {"GEMINI_API_KEY", "Gemini API Key", "Provider Keys",
     "Used by Gemini chat, live voice, image, and video providers.", true},
    {"GOOGLE_API_KEY", "Google API Key", "Provider Keys",
     "Fallback key used by Google/Gemini-backed tools.", true},
    {"MINIMAX_API_KEY", "MiniMax API Key", "Provider Keys",
     "Used by MiniMax TTS and MiniMax media skills.", true},
    {"MAGICIAN_MINIMAX_GROUP_ID", "MiniMax Group ID", "Provider Keys",
     "MiniMax account group identifier required by MiniMax audio APIs.", false},
    {"VEO31_API_KEY", "Veo API Key", "Provider Keys",
     "Optional direct key for the Veo 3.1 video generation capability.", true},
    {"DEEPSEEK_API_KEY", "DeepSeek API Key", "Provider Keys",
     "Used by DeepSeek LLM profiles when configured.", true},
    {"SARVAM_API_KEY", "Sarvam API Key", "Provider Keys",
     "Used by Sarvam (Indic-language) LLM profiles when configured.", true},
    {"OPENROUTER_API_KEY", "OpenRouter API Key", "Provider Keys",
     "Used by OpenRouter LLM profiles when configured.", true},
    {"EXA_API_KEY", "Exa API Key", "Provider Keys",
     "Used by web research and search skills.", true},
    {"TAVILY_API_KEY", "Tavily API Key", "Provider Keys",
     "Used by web research and search skills.", true},
    {"CLOAKBROWSER_LICENSE_KEY", "CloakBrowser License Key", "Provider Keys",
     "Unlocks the current CloakBrowser binary; free keys permit one "
     "concurrent session.",
     true},
    {"MAGICIAN_ENV", "Backend environment", "Runtime",
     "Runtime environment label for backend services.", false},
    {"MAGICIAN_RUNTIME_MODE", "Runtime Mode", "Runtime",
     "Runtime mode passed to the backend by the supervisor.", false},
    {"MAGICIAN_PORT", "Magician backend port", "Runtime",
     "Override port for the Magician backend.", false},
    {"MAGICUTOR_PORT", "Magicutor Port", "Runtime",
     "Override port for Magicutor.", false},
    {"MAGICIAN_HOST_GATEWAY_URL", "Host Gateway URL", "Runtime",
     "Loopback URL runtime services use to reach desktop-native services.",
     false},
    {"MAGICIAN_DESKTOP_MANAGE_RUNTIME", "Desktop Manages Runtime", "Runtime",
     "Set to 0/false to let Makefile or another supervisor own services.",
     false},
    {"MAGICIAN_CONFIG_PATH", "Magician backend config path", "Runtime",
     "Optional path to magician-config.yaml.", false},
    {"MAGICIAN_STORAGE_PATH", "Storage Path", "Runtime",
     "Optional root for artifact and storage data.", false},
    {"MAGICIAN_ROOT_DIR", "Runtime Root Directory", "Runtime",
     "Optional runtime root override used before the default storage path.",
     false},
    {"MAGICIAN_OWNER_KAPSO_IDENTITIES", "Kapso Owner Identities", "Access",
     "Private comma-separated Kapso/WhatsApp sender identities referenced by "
     "envoy.owner_identity_envs.",
     true},
    {"MAGICIAN_OWNER_TELEGRAM_IDENTITIES", "Telegram Owner Identities",
     "Access",
     "Private comma-separated Telegram numeric chat ids referenced by "
     "envoy.owner_identity_envs.",
     true},
    {"MAGICIAN_OWNER_AGENTMAIL_IDENTITIES", "AgentMail Owner Identities",
     "Access",
     "Private comma-separated AgentMail owner email identities referenced by "
     "envoy.owner_identity_envs.",
     true},
    {"MAGICIAN_OLLAMA_KEEP_ALIVE", "Ollama Keep Alive", "Runtime",
     "Override runtime.ollama.keep_alive for local Ollama model residency.",
     false},
    {"MAGICLLM_OLLAMA_KEEP_ALIVE", "MagicLLM Ollama Keep Alive", "Runtime",
     "Lower-level Ollama provider override; prefer runtime.ollama.keep_alive "
     "or MAGICIAN_OLLAMA_KEEP_ALIVE.",
     false},
    {"MAGICIAN_OLLAMA_EMBEDDING_KEEP_ALIVE", "Ollama Embedding Keep Alive",
     "Runtime",
     "Embedding-specific Ollama keep_alive override for vector and memory "
     "index calls.",
     false},
    {"MAGICIAN_MEMORY_EMBEDDING_KEEP_ALIVE", "Memory Embedding Keep Alive",
     "Runtime",
     "Legacy memory-index embedding keep_alive override; prefer "
     "runtime.ollama.keep_alive.",
     false},
    {"MAGICIAN_MEMORY_OLLAMA_KEEP_ALIVE", "Memory Ollama Keep Alive", "Runtime",
     "Legacy memory Ollama keep_alive override; prefer "
     "runtime.ollama.keep_alive.",
     false},
    {"MEET_BOT_STT", "Meeting STT Mode", "Meetings",
     "Meeting transcription mode, such as local or cloud.", false},
    {"MEET_BOT_STT_SEGMENT_SECS", "Meeting STT Segment Seconds", "Meetings",
     "Chunk duration for meeting STT capture.", false},
    {"MEET_LISTEN_AUTO_STOP_SECS", "Passive Listen Auto Stop", "Meetings",
     "Idle auto-stop duration for passive meeting listening.", false},
    {"MEET_LISTEN_MAX_SECS", "Passive Listen Max Duration", "Meetings",
     "Maximum duration for passive meeting listening.", false},
    {"MEET_BOT_THREAD", "Meeting Thread", "Meetings",
     "Default chat thread used by meeting transcripts and responses.", false},
    {"MEET_BOT_TTS_VOICE", "Meeting TTS Voice", "Meetings",
     "Optional voice override for meeting responses.", false},
    {"MEET_BOT_TTS_MODEL", "Meeting TTS Model", "Meetings",
     "Optional TTS model override for meeting responses.", false},
    {"MEET_BOT_OLLAMA_KEEP_ALIVE", "Meeting Ollama Keep Alive", "Meetings",
     "Meeting fallback summarizer keep_alive override; prefer "
     "runtime.ollama.keep_alive.",
     false},
    {"MAGICIAN_MACOS_SPEECH_HELPER_BIN", "macOS Speech Helper", "Host Helpers",
     "Override path for the macOS speech helper binary.", false},
    {"MAGICIAN_MACOS_MEET_AUDIO_BIN", "macOS Meeting Audio Helper",
     "Host Helpers", "Override path for the macOS meeting audio helper binary.",
     false},
    {"MAGICIAN_MACOS_PRESENCE_HOST_BIN", "macOS Presence Host", "Host Helpers",
     "Override path for the macOS presence host binary.", false},
    {"MAGICIAN_VOSK_MODEL_DIR", "Vosk Model Directory", "Host Helpers",
     "Override path for the local wake-word Vosk model.", false},
});

// config_path_for_env_key (env_file.rs:431-456).
constexpr auto kConfigPaths =
    std::to_array<std::pair<std::string_view, std::string_view>>({
        {"OPENAI_API_KEY", "llm.router.profiles.*.api_key_env"},
        {"ANTHROPIC_API_KEY", "llm.router.profiles.*.api_key_env"},
        {"GEMINI_API_KEY", "llm.router.profiles.*.api_key_env"},
        {"GOOGLE_API_KEY", "llm.router.profiles.*.api_key_env"},
        {"DEEPSEEK_API_KEY", "llm.router.profiles.*.api_key_env"},
        {"OPENROUTER_API_KEY", "llm.router.profiles.*.api_key_env"},
        {"SARVAM_API_KEY", "llm.router.profiles.*.api_key_env"},
        {"MINIMAX_API_KEY", "media.tts.providers.*.api_key_env"},
        {"MAGICIAN_MINIMAX_GROUP_ID", "media.tts.providers.*.group_id_env"},
        {"MAGICIAN_CONFIG_PATH", "magician-config.yaml path override"},
        {"MAGICIAN_STORAGE_PATH", "storage_path"},
        {"MAGICIAN_ROOT_DIR", "storage_path"},
        {"MAGICIAN_PORT", "network.magician_port"},
        {"MAGICUTOR_PORT", "network.magicutor_port"},
        {"MAGICIAN_OWNER_KAPSO_IDENTITIES", "envoy.owner_identity_envs"},
        {"MAGICIAN_OWNER_TELEGRAM_IDENTITIES", "envoy.owner_identity_envs"},
        {"MAGICIAN_OWNER_AGENTMAIL_IDENTITIES", "envoy.owner_identity_envs"},
        {"MAGICIAN_OLLAMA_KEEP_ALIVE", "runtime.ollama.keep_alive"},
        {"MAGICLLM_OLLAMA_KEEP_ALIVE", "runtime.ollama.keep_alive"},
        {"MAGICIAN_OLLAMA_EMBEDDING_KEEP_ALIVE", "runtime.ollama.keep_alive"},
        {"MAGICIAN_MEMORY_EMBEDDING_KEEP_ALIVE", "runtime.ollama.keep_alive"},
        {"MAGICIAN_MEMORY_OLLAMA_KEEP_ALIVE", "runtime.ollama.keep_alive"},
        {"MEET_BOT_OLLAMA_KEEP_ALIVE", "runtime.ollama.keep_alive"},
        {"MEET_BOT_TTS_VOICE", "media.tts.providers.*.voice"},
        {"MEET_BOT_TTS_MODEL", "media.tts.providers.*.model"},
    });

// The index of `key` in kKnownEnvKeys.
std::optional<size_t> KnownRank(std::string_view key) {
  for (size_t i = 0; i < kKnownEnvKeys.size(); ++i) {
    if (kKnownEnvKeys[i].key == key) {
      return i;
    }
  }
  return std::nullopt;
}

std::optional<std::string_view> ConfigPathFor(std::string_view key) {
  for (const auto& [known, path] : kConfigPaths) {
    if (known == key) {
      return path;
    }
  }
  return std::nullopt;
}

// The UTF-8 encodings of the characters outside ASCII that Rust's
// char::is_whitespace takes, Unicode's White_Space: U+0085, U+00A0,
// U+1680, U+2000-U+200A, U+2028, U+2029, U+202F, U+205F and U+3000.
constexpr auto kNonAsciiWhiteSpace = std::to_array<std::string_view>({
    "\xC2\x85",     "\xC2\xA0",     "\xE1\x9A\x80", "\xE2\x80\x80",
    "\xE2\x80\x81", "\xE2\x80\x82", "\xE2\x80\x83", "\xE2\x80\x84",
    "\xE2\x80\x85", "\xE2\x80\x86", "\xE2\x80\x87", "\xE2\x80\x88",
    "\xE2\x80\x89", "\xE2\x80\x8A", "\xE2\x80\xA8", "\xE2\x80\xA9",
    "\xE2\x80\xAF", "\xE2\x81\x9F", "\xE3\x80\x80",
});

// The size in bytes of the White_Space character `text` starts with
// (char::is_whitespace, TAB, LF, VT, FF, CR and space among them), or 0.
size_t WhiteSpaceSize(std::string_view text) {
  if (text.empty()) {
    return 0;
  }
  switch (text.front()) {
    case '\t':
    case '\n':
    case '\v':
    case '\f':
    case '\r':
    case ' ':
      return 1;
    default:
      break;
  }
  for (std::string_view space : kNonAsciiWhiteSpace) {
    if (text.starts_with(space)) {
      return space.size();
    }
  }
  return 0;
}

// dotenvy's ParseState (dotenvy 0.15.7 iter.rs:73-82).
enum class QuoteState {
  kComplete,
  kEscape,
  kStrongOpen,
  kStrongOpenEscape,
  kWeakOpen,
  kWeakOpenEscape,
  kComment,
  kWhiteSpace,
};

// eval_end_state (iter.rs:84-123): the state after `line`, a physical line
// with its line break, read on from `state`. Outside quotes a `\` escapes
// the next character, and a `#` after whitespace makes the rest of the line
// a comment. Inside either quote a `\` escapes the next character, so `\'`
// and `\"` do not close one. The UTF-8 is read a byte at a time: only ASCII
// bytes are special, and a character outside ASCII moves the state as each
// of its bytes would, except White_Space, which is taken whole. For
// kComment, `*comment_at` is the offset in `line` of the `#`, where dotenvy
// cuts the entry (iter.rs:169-171).
QuoteState EvalEndState(QuoteState state,
                        std::string_view line,
                        size_t* comment_at) {
  const size_t line_size = line.size();
  // The arms kComplete and kWhiteSpace share: `\`, `"`, `'`, and any other
  // character, whitespace again included for kWhiteSpace.
  const auto outside_quotes = [](char ch) {
    switch (ch) {
      case '\\':
        return QuoteState::kEscape;
      case '"':
        return QuoteState::kWeakOpen;
      case '\'':
        return QuoteState::kStrongOpen;
      default:
        return QuoteState::kComplete;
    }
  };
  while (!line.empty()) {
    const char ch = line.front();
    size_t size = 1;
    switch (state) {
      case QuoteState::kWhiteSpace:
        if (ch == '#') {
          *comment_at = line_size - line.size();
          return QuoteState::kComment;
        }
        state = outside_quotes(ch);
        break;
      case QuoteState::kEscape:
        state = QuoteState::kComplete;
        break;
      case QuoteState::kComplete:
        // LF and CR are whitespace, but leave kComplete as it is.
        if (const size_t space =
                (ch == '\n' || ch == '\r') ? 0 : WhiteSpaceSize(line)) {
          size = space;
          state = QuoteState::kWhiteSpace;
        } else {
          state = outside_quotes(ch);
        }
        break;
      case QuoteState::kWeakOpen:
        state = ch == '\\'  ? QuoteState::kWeakOpenEscape
                : ch == '"' ? QuoteState::kComplete
                            : QuoteState::kWeakOpen;
        break;
      case QuoteState::kWeakOpenEscape:
        state = QuoteState::kWeakOpen;
        break;
      case QuoteState::kStrongOpen:
        state = ch == '\\'   ? QuoteState::kStrongOpenEscape
                : ch == '\'' ? QuoteState::kComplete
                             : QuoteState::kStrongOpen;
        break;
      case QuoteState::kStrongOpenEscape:
        state = QuoteState::kStrongOpen;
        break;
      case QuoteState::kComment:
        // Not reached: kWhiteSpace returns on a `#`, and EnvEntries never
        // passes kComment in. dotenvy panics here.
        return QuoteState::kComment;
    }
    line.remove_prefix(size);
  }
  return state;
}

// The size in bytes of the White_Space character `text` ends with, or 0.
// UTF-8 is self-synchronising, so a suffix that is a whole White_Space
// encoding is that character.
size_t TrailingWhiteSpaceSize(std::string_view text) {
  if (text.empty()) {
    return 0;
  }
  if (static_cast<unsigned char>(text.back()) < 0x80) {
    return WhiteSpaceSize(text.substr(text.size() - 1));
  }
  for (std::string_view space : kNonAsciiWhiteSpace) {
    if (text.ends_with(space)) {
      return space.size();
    }
  }
  return 0;
}

// str::trim_start and str::trim_end, which take White_Space.
std::string_view SkipWhiteSpace(std::string_view text) {
  while (const size_t size = WhiteSpaceSize(text)) {
    text.remove_prefix(size);
  }
  return text;
}

std::string_view TrimEndWhiteSpace(std::string_view text) {
  while (const size_t size = TrailingWhiteSpaceSize(text)) {
    text.remove_suffix(size);
  }
  return text;
}

// Whether `line` is, after White_Space, a `#` (iter.rs:144-148).
bool IsCommentLine(std::string_view line) {
  return SkipWhiteSpace(line).starts_with('#');
}

// One entry of the file as dotenvy's line reader groups lines
// (QuotedLines, iter.rs:125-179): a physical line, and the lines after it
// while it leaves a quote open.
struct EnvEntry {
  // Each without its line break, as str::lines gives them: split at LF,
  // dropping a CR right before it; a final LF ends the last line without
  // starting another. The editor writes these.
  std::vector<std::string_view> lines;
  // What QuotedLines hands parse_line: the entry's physical lines as read,
  // the line breaks between them included, without the final LF (and a CR
  // before it), or up to a comment's `#`. Empty for a comment line. Of an
  // entry the file ends inside, everything to the end of the file.
  std::string_view text;
  // False when the file ends inside the entry: a quote left open, or a
  // last line without a line break that leaves eval_end_state in Escape
  // or WhiteSpace, as one ending in an odd run of `\` or of whitespace
  // does. dotenvy fails such an entry and sets nothing of it
  // (iter.rs:136-141). Only the last entry can be.
  bool complete = true;
  // Where the entry's second physical line starts in the text read, or 0
  // for an entry of one line.
  size_t second_line_at = 0;
};

// The entries of `content` from offset `from`, which starts a line, as
// dotenvy reads them: a UTF-8 byte order mark at the start of `content` is
// skipped (iter.rs:58-66), a comment line is one entry whatever quotes it
// holds, and a line that begins inside an open quote belongs to the entry
// before it, so it is never read as a key.
std::vector<EnvEntry> EnvEntriesFrom(std::string_view content, size_t from) {
  constexpr std::string_view kByteOrderMark = "\xEF\xBB\xBF";
  std::vector<EnvEntry> entries;
  QuoteState state = QuoteState::kComplete;
  // Where the current entry's text starts in `content`.
  size_t start = from;
  size_t next = from;
  while (next < content.size()) {
    size_t read_start = next;
    const size_t end = content.find('\n', read_start);
    next = end == std::string_view::npos ? content.size() : end + 1;
    // The physical line with its line break: what dotenvy reads.
    std::string_view read = content.substr(read_start, next - read_start);
    std::string_view line = read;
    if (line.ends_with('\n')) {
      line.remove_suffix(1);
      if (line.ends_with('\r')) {
        line.remove_suffix(1);
      }
    }
    if (read_start == 0 && read.starts_with(kByteOrderMark)) {
      read.remove_prefix(kByteOrderMark.size());
      read_start += kByteOrderMark.size();
    }
    if (state != QuoteState::kComplete) {
      if (entries.back().lines.size() == 1) {
        entries.back().second_line_at = read_start;
      }
      entries.back().lines.push_back(line);
    } else {
      entries.emplace_back();
      entries.back().lines.push_back(line);
      start = read_start;
      if (IsCommentLine(read)) {
        continue;
      }
    }
    size_t comment_at = 0;
    state = EvalEndState(state, read, &comment_at);
    EnvEntry& entry = entries.back();
    if (state == QuoteState::kComment) {
      entry.text = content.substr(start, read_start + comment_at - start);
      state = QuoteState::kComplete;
    } else {
      entry.text = content.substr(start, next - start);
      if (state == QuoteState::kComplete && entry.text.ends_with('\n')) {
        entry.text.remove_suffix(1);
        if (entry.text.ends_with('\r')) {
          entry.text.remove_suffix(1);
        }
      }
    }
    entry.complete = state == QuoteState::kComplete;
  }
  return entries;
}

// The file's entries.
std::vector<EnvEntry> EnvEntries(std::string_view content) {
  return EnvEntriesFrom(content, 0);
}

// char::is_alphanumeric: the Alphabetic property, or a number (Nd, Nl,
// No). ICU's Unicode version may differ from the one of Rust's standard
// library in characters added since.
bool IsUnicodeAlphanumeric(base_icu::UChar32 code_point) {
  if (code_point < 0x80) {
    return base::IsAsciiAlphaNumeric(static_cast<char>(code_point));
  }
  return u_isUAlphabetic(code_point) ||
         (U_GET_GC_MASK(code_point) & U_GC_N_MASK) != 0;
}

// The substitution states of parse_value (parse.rs:116-121).
enum class Substitution { kNone, kBlock, kEscapedBlock };

// A value as parse_value reads it.
struct EnvParsedValue {
  // The value, without the text of any substitution.
  std::string text;
  // Whether a `$` started a substitution: the value dotenvy sets then
  // depends on the backend's environment, not on the file alone.
  bool expanded = false;
};

// parse_value (dotenvy 0.15.7 parse.rs:123-258), character for character.
// nullopt where dotenvy answers Err(LineParse). Outside single quotes a `$`
// starts a substitution, which dotenvy fills from the backend's process
// environment and the file's earlier entries. The browser knows neither (and
// its own environment must not reach a page), so the text of a substitution
// is not computed: the value is `expanded`, and is never shown or compared.
std::optional<EnvParsedValue> ParseDotenvValue(std::string_view input) {
  bool strong_quote = false;
  bool weak_quote = false;
  bool escaped = false;
  bool expecting_end = false;
  Substitution substitution = Substitution::kNone;
  bool name_empty = true;
  EnvParsedValue value;
  size_t index = 0;
  while (index < input.size()) {
    const size_t start = index;
    base_icu::UChar32 c = static_cast<unsigned char>(input[index]);
    if (c >= 0x80 && !base::ReadUnicodeCharacter(input, &index, &c)) {
      // Not reached: the editor reads UTF-8 only.
      return std::nullopt;
    }
    ++index;
    const std::string_view character = input.substr(start, index - start);
    if (expecting_end) {
      // k=v #comment, but not k=v w (parse.rs:139-150).
      if (c == ' ' || c == '\t') {
        continue;
      }
      if (c == '#') {
        break;
      }
      return std::nullopt;
    } else if (escaped) {
      switch (c) {
        case '\\':
        case '\'':
        case '"':
        case '$':
        case ' ':
          value.text.append(character);
          break;
        case 'n':
          value.text.push_back('\n');
          break;
        default:
          return std::nullopt;
      }
      escaped = false;
    } else if (strong_quote) {
      if (c == '\'') {
        strong_quote = false;
      } else {
        value.text.append(character);
      }
    } else if (substitution != Substitution::kNone) {
      if (IsUnicodeAlphanumeric(c)) {
        name_empty = false;
      } else if (substitution == Substitution::kBlock) {
        if (c == '{' && name_empty) {
          substitution = Substitution::kEscapedBlock;
        } else {
          // apply_substitution, then the character that ended the name.
          name_empty = true;
          if (c == '$') {
            substitution = Substitution::kBlock;
          } else {
            substitution = Substitution::kNone;
            value.text.append(character);
          }
        }
      } else if (c == '}') {
        substitution = Substitution::kNone;
        name_empty = true;
      } else {
        name_empty = false;
      }
    } else if (c == '$') {
      substitution = Substitution::kBlock;
      value.expanded = true;
    } else if (weak_quote) {
      if (c == '"') {
        weak_quote = false;
      } else if (c == '\\') {
        escaped = true;
      } else {
        value.text.append(character);
      }
    } else if (c == '\'') {
      strong_quote = true;
    } else if (c == '"') {
      weak_quote = true;
    } else if (c == '\\') {
      escaped = true;
    } else if (c == ' ' || c == '\t') {
      expecting_end = true;
    } else {
      value.text.append(character);
    }
  }
  if (substitution == Substitution::kEscapedBlock || strong_quote ||
      weak_quote) {
    return std::nullopt;
  }
  return value;
}

// parse_key (parse.rs:76-94): [A-Za-z_][A-Za-z0-9_.]*, taken from the
// front of `rest`.
std::optional<std::string_view> ParseDotenvKey(std::string_view& rest) {
  if (rest.empty() ||
      !(base::IsAsciiAlpha(rest.front()) || rest.front() == '_')) {
    return std::nullopt;
  }
  size_t end = 1;
  while (end < rest.size() && (base::IsAsciiAlphaNumeric(rest[end]) ||
                               rest[end] == '_' || rest[end] == '.')) {
    ++end;
  }
  const std::string_view key = rest.substr(0, end);
  rest.remove_prefix(end);
  return key;
}

// What parse_line (parse.rs:41-74) makes of one entry's text.
struct DotenvLine {
  // An empty or comment line: Ok(None), nothing set.
  bool blank = false;
  // The key, once it and its `=` are read (an `export` prefix skipped).
  std::optional<std::string_view> key;
  // The value, when the whole entry parses: Ok(Some).
  std::optional<EnvParsedValue> value;
};

DotenvLine ParseDotenvLine(std::string_view text) {
  DotenvLine line;
  std::string_view rest = SkipWhiteSpace(TrimEndWhiteSpace(text));
  if (rest.empty() || rest.starts_with('#')) {
    line.blank = true;
    return line;
  }
  std::optional<std::string_view> key = ParseDotenvKey(rest);
  if (!key) {
    return line;
  }
  rest = SkipWhiteSpace(rest);
  // `export` is a prefix, or a key of its own when an `=` follows it.
  if (*key == "export" && !rest.starts_with('=')) {
    key = ParseDotenvKey(rest);
    if (!key) {
      return line;
    }
    rest = SkipWhiteSpace(rest);
  }
  if (!rest.starts_with('=')) {
    return line;
  }
  rest.remove_prefix(1);
  line.key = key;
  rest = SkipWhiteSpace(rest);
  if (rest.empty() || rest.starts_with('#')) {
    line.value = EnvParsedValue();
    return line;
  }
  line.value = ParseDotenvValue(rest);
  return line;
}

// escape_double_quoted (env_file.rs:369-376).
std::string EscapeDoubleQuoted(std::string_view value) {
  std::string output;
  for (const char ch : value) {
    switch (ch) {
      case '\\':
        output.append("\\\\");
        break;
      case '"':
        output.append("\\\"");
        break;
      case '\n':
        output.append("\\n");
        break;
      case '\r':
        output.append("\\r");
        break;
      case '\t':
        output.append("\\t");
        break;
      default:
        output.push_back(ch);
        break;
    }
  }
  return output;
}

bool IsPlainValueChar(char ch) {
  switch (ch) {
    case '_':
    case '-':
    case '.':
    case '/':
    case ':':
    case '@':
    case '%':
    case '+':
    case '=':
    case ',':
      return true;
    default:
      return base::IsAsciiAlphaNumeric(ch);
  }
}

// render_env_assignment (env_file.rs:353-367), but a value with a `$` and
// no `'` is single-quoted. dotenvy, the backend's loader, expands `$NAME`
// in a bare or double-quoted value (dotenvy 0.15.7 parse.rs:212-217), so
// Tauri's double quotes change such a value, a password say. Inside single
// quotes dotenvy and Tauri's parser both read every character as it is.
// SaveEnvValue checks the result with ParseEnvFile, dotenvy's parser. A
// value with both would keep Tauri's double quotes, which
// dotenvy cannot load, and so would a single-quoted value ending in an odd
// run of `\`; a save refuses both (IsSavableEnvValue).
std::string RenderEnvAssignment(std::string_view key, std::string_view value) {
  if (value.empty()) {
    return base::StrCat({key, "="});
  }
  if (std::ranges::all_of(value, IsPlainValueChar)) {
    return base::StrCat({key, "=", value});
  }
  if (value.find('$') != std::string_view::npos &&
      value.find('\'') == std::string_view::npos) {
    return base::StrCat({key, "='", value, "'"});
  }
  return base::StrCat({key, "=\"", EscapeDoubleQuoted(value), "\""});
}

// A byte dotenvy or the backend cannot take in a value: dotenvy has no
// escape for TAB or CR and stops loading the file at one (parse.rs:156-161),
// and a NUL makes the backend's set_var panic. LF is refused with them; a
// value is one line.
bool IsControlByte(char ch) {
  const unsigned char byte = static_cast<unsigned char>(ch);
  return byte < 0x20 || byte == 0x7F;
}

// Whether `value` ends in an odd run of `\`.
bool EndsInOddBackslashRun(std::string_view value) {
  const size_t last_other = value.find_last_not_of('\\');
  const size_t run = last_other == std::string_view::npos
                         ? value.size()
                         : value.size() - 1 - last_other;
  return run % 2 == 1;
}

// Whether a save may write `value`: at most kMaxEnvValueBytes, no control
// byte, and, for a value with a `$`, neither a `'` nor an odd run of `\` at
// its end. dotenvy 0.15.7, the backend's loader, reads neither rendering
// back. Double-quoted (a `'` rules out single quotes), it expands `$NAME`
// (parse.rs:212-217), and a `$NAME` just before the closing `"` pushes the
// `"` raw and leaves the quote open, so the line fails to load
// (parse.rs:171-196). Single-quoted, its line reader takes a `\` inside the
// quotes as an escape (iter.rs:112-117), so a last odd `\` hides the closing
// `'` and the value runs on into the following lines. Every value this
// passes, RenderEnvAssignment writes so that dotenvy reads it back
// unchanged. ParseSaveEnvironmentValueArgs checks it before the click, and
// SaveEnvValue again for an edit built any other way.
bool IsSavableEnvValue(std::string_view value) {
  if (value.size() > kMaxEnvValueBytes ||
      std::ranges::any_of(value, IsControlByte)) {
    return false;
  }
  if (value.find('$') == std::string_view::npos) {
    return true;
  }
  return value.find('\'') == std::string_view::npos &&
         !EndsInOddBackslashRun(value);
}

// One read of the file: its text, and what identifies the bytes read, so a
// save can tell whether the file changed before it replaces it (X3 s6 r1
// I2).
struct EnvFileState {
  // nullopt when nothing is at the path.
  std::optional<std::string> content;
  // From fstat of the descriptor read, for an existing file.
  dev_t device = 0;
  ino_t inode = 0;
  off_t size = 0;
  struct timespec modified = {};
  mode_t mode = 0;
  // SHA-256 of `content`.
  std::array<uint8_t, crypto::hash::kSha256Size> sha256 = {};
};

// The snapshot's "version" (X3 s6 r1 I2): HMAC-SHA-256, under a key drawn at
// random once per browser process, of whether the file exists and of its
// bytes, in lowercase hex. It changes whenever the text does. It says
// nothing about the text: without the key, no guess at a value can be
// checked against it.
std::string EnvFileVersion(bool exists, std::string_view content) {
  static const std::array<uint8_t, crypto::hash::kSha256Size> key =
      crypto::RandBytesAsArray<crypto::hash::kSha256Size>();
  const std::string data = base::StrCat({exists ? "1" : "0", content});
  return base::HexEncodeLower(
      crypto::hmac::SignSha256(key, base::as_byte_span(data)));
}

bool IsEnvFileVersion(std::string_view text) {
  return text.size() == 2 * crypto::hash::kSha256Size &&
         std::ranges::all_of(text, [](char ch) {
           return base::IsAsciiDigit(ch) || (ch >= 'a' && ch <= 'f');
         });
}

// Whether `now` is the file `before` read: nothing at the path both times,
// or the same device, inode, size, modification time and SHA-256. The mode
// too, since the save gives the new file the mode it read: a chmod made
// in between (which leaves the modification time) is not undone.
bool SameEnvFile(const EnvFileState& before, const EnvFileState& now) {
  if (!before.content.has_value() || !now.content.has_value()) {
    return !before.content.has_value() && !now.content.has_value();
  }
  return before.device == now.device && before.inode == now.inode &&
         before.size == now.size &&
         before.modified.tv_sec == now.modified.tv_sec &&
         before.modified.tv_nsec == now.modified.tv_nsec &&
         before.mode == now.mode && before.sha256 == now.sha256;
}

// read_env_file_lossy (env_file.rs:234-240): the file's text, or nullopt
// when nothing is at `path`, with its identity. Tauri's read_to_string also
// refuses text that is not UTF-8. Only a regular file is read, as
// port_check's ReadInfoPlist does: lstat must find one, and the file opened
// without following a link or waiting for a FIFO's writer must still be it.
// Anything else (a link, a FIFO, a folder) is refused with a fixed text, so
// a pool task or the lifecycle sequence never blocks on it (self review r1
// m7). Tauri reads through a link.
base::expected<EnvFileState, std::string> ReadEnvFileLossy(
    const base::FilePath& path) {
  const std::string failed = base::StrCat({"failed to read ", path.value()});
  const std::string not_regular =
      base::StrCat({failed, ": not a regular file"});
  // ReadFileToStringWithMaxSize's rule, which this read replaced.
  if (path.ReferencesParent()) {
    return base::unexpected(failed);
  }
  struct stat checked = {};
  if (lstat(path.value().c_str(), &checked) != 0) {
    if (errno == ENOENT) {
      return EnvFileState();
    }
    return base::unexpected(failed);
  }
  if (!S_ISREG(checked.st_mode)) {
    return base::unexpected(not_regular);
  }
  const base::ScopedFD fd(HANDLE_EINTR(open(
      path.value().c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)));
  if (!fd.is_valid()) {
    return base::unexpected(failed);
  }
  struct stat opened = {};
  if (fstat(fd.get(), &opened) != 0 || !S_ISREG(opened.st_mode) ||
      opened.st_dev != checked.st_dev || opened.st_ino != checked.st_ino) {
    return base::unexpected(not_regular);
  }
  if (opened.st_size < 0 ||
      static_cast<uint64_t>(opened.st_size) > kMaxEnvFileBytes) {
    return base::unexpected(failed);
  }
  std::string content(static_cast<size_t>(opened.st_size), '\0');
  if (!content.empty() &&
      !base::ReadFromFD(fd.get(), base::span<char>(content))) {
    return base::unexpected(failed);
  }
  if (!base::IsStringUTF8AllowingNoncharacters(content)) {
    return base::unexpected(
        base::StrCat({failed, ": stream did not contain valid UTF-8"}));
  }
  EnvFileState state;
  state.device = opened.st_dev;
  state.inode = opened.st_ino;
  state.size = opened.st_size;
#if BUILDFLAG(IS_APPLE)
  state.modified = opened.st_mtimespec;
#else
  state.modified = opened.st_mtim;
#endif
  state.mode = opened.st_mode;
  state.sha256 = crypto::hash::Sha256(content);
  state.content = std::move(content);
  return state;
}

// Whether `name` is one ReplaceEnvFileIfUnchanged's temporary file for
// `path` can have: CreateAndOpenTemporaryFileInDir's template for a name
// prefix (GetTempTemplate, file_util_posix.cc), FormatTemporaryFileName of
// "<base name>.XXXXXX", hidden, with mkstemp's six letters or digits for
// the Xs. For `/r/.env` that is `.<BaseBundleID>..env.` and six of them.
bool IsEnvTemporaryFileName(std::string_view name, const base::FilePath& path) {
  constexpr size_t kRandom = 6;
  const std::string pattern =
      base::FormatTemporaryFileName(
          base::StrCat({path.BaseName().value(), ".XXXXXX"}), /*hidden=*/true)
          .value();
  return name.size() == pattern.size() &&
         name.substr(0, name.size() - kRandom) ==
             std::string_view(pattern).substr(0, pattern.size() - kRandom) &&
         std::ranges::all_of(name.substr(name.size() - kRandom), [](char ch) {
           return base::IsAsciiAlphaNumeric(ch);
         });
}

// X3 x3fix-eacces r1 m3: the temporary files a save of `path` left beside
// it when the browser died between the write and the rename, or when its
// DeleteFile failed. They hold the keys the file held then, so a key the
// user later removes or rotates would outlive the edit. A save runs under
// the per-user lifecycle lease, so no other save is writing one: each is a
// leftover, whatever its age. Only a regular file of this user with exactly
// that name goes, unlinked through the folder's descriptor; a link is never
// followed, and the file itself and every other name are left alone. A
// failure leaves the file to the next save.
void RemoveStaleEnvTemporaryFiles(const base::FilePath& path) {
  const base::FilePath parent = path.DirName();
  const base::ScopedFD dir(HANDLE_EINTR(
      open(parent.value().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
  if (!dir.is_valid()) {
    return;
  }
  // The names only: nothing is stat()ed through a link.
  base::FileEnumerator entries(parent, /*recursive=*/false,
                               base::FileEnumerator::NAMES_ONLY);
  for (base::FilePath entry = entries.Next(); !entry.empty();
       entry = entries.Next()) {
    const std::string name = entry.BaseName().value();
    if (name == path.BaseName().value() ||
        !IsEnvTemporaryFileName(name, path)) {
      continue;
    }
    struct stat info = {};
    if (fstatat(dir.get(), name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0 ||
        !S_ISREG(info.st_mode) || info.st_uid != geteuid()) {
      continue;
    }
    std::ignore = unlinkat(dir.get(), name.c_str(), 0);
  }
}

// write_env_file_atomically (env_file.rs:242-253) with a compare-and-swap
// (X3 s6 r1 I2): the parent made, then the new content written to a
// temporary file beside the file, then, right before that file is renamed
// over the file, the file read again. Unless it is still what `read` found
// (SameEnvFile), nothing is renamed and the answer is kEnvFileChangedText:
// Magican Desktop or another browser may have saved it in between, and
// that edit must not be lost. An existing file's permissions are kept; a
// new one is the temporary file's 0600. The temporary file never outlives
// the call, unless the browser dies first; the next save then removes it
// (RemoveStaleEnvTemporaryFiles). `before_check` runs right before the
// second read (a test seam). A writer that changes the file after that
// read, and before the rename, is not seen: nothing short of a lock every
// writer takes closes that last window.
base::expected<void, std::string> ReplaceEnvFileIfUnchanged(
    const base::FilePath& path,
    std::string_view content,
    const EnvFileState& read,
    base::FunctionRef<void()> before_check) {
  const base::FilePath parent = path.DirName();
  if (!base::CreateDirectory(parent)) {
    return base::unexpected(
        base::StrCat({"failed to create ", parent.value()}));
  }
  const std::string failed = base::StrCat({"failed to replace ", path.value()});
  base::FilePath temp;
  base::File file = base::CreateAndOpenTemporaryFileInDir(
      parent, &temp, /*additional_flags=*/0, path.BaseName().value());
  if (!file.IsValid()) {
    return base::unexpected(failed);
  }
  const auto refuse = [&temp](std::string error) {
    base::DeleteFile(temp);
    return base::unexpected(std::move(error));
  };
  const bool written = (content.empty() || file.WriteAtCurrentPosAndCheck(
                                               base::as_byte_span(content))) &&
                       file.Flush();
  file.Close();
  if (!written) {
    return refuse(failed);
  }
  if (read.content.has_value()) {
    // On failure the file gets the temporary file's 0600.
    base::SetPosixFilePermissions(temp, read.mode & base::FILE_PERMISSION_MASK);
  }
  before_check();
  const base::expected<EnvFileState, std::string> now = ReadEnvFileLossy(path);
  if (!now.has_value() || !SameEnvFile(read, *now)) {
    return refuse(kEnvFileChangedText);
  }
  if (!base::ReplaceFile(temp, path, /*error=*/nullptr)) {
    return refuse(failed);
  }
  return base::ok();
}

base::expected<base::DictValue, std::string> SnapshotOf(
    const ActiveEnvFile& file) {
  base::expected<EnvFileState, std::string> state = ReadEnvFileLossy(file.path);
  if (!state.has_value()) {
    return base::unexpected(std::move(state.error()));
  }
  // path.is_file(): only a regular file is read.
  return EnvSnapshotValue(file, state->content.has_value(),
                          state->content.value_or(std::string()));
}

// SaveEnvValue, with ReplaceEnvFileIfUnchanged's test seam.
base::expected<base::DictValue, std::string> SaveEnvValueChecked(
    const ActiveEnvFile& file,
    const EnvValueEdit& edit,
    base::FunctionRef<void()> before_check) {
  // ParseSaveEnvironmentValueArgs refuses these before the click; an edit
  // built any other way is refused here, before the file is read.
  if (!IsValidEnvKey(edit.key) || IsServerSetupEnvKey(edit.key)) {
    return base::unexpected(kKeyNotEditableText);
  }
  if (edit.value && !IsSavableEnvValue(*edit.value)) {
    return base::unexpected(kValueNotSavableText);
  }
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::expected<EnvFileState, std::string> read =
      ReadEnvFileLossy(file.path);
  if (!read.has_value()) {
    return base::unexpected(read.error());
  }
  // A path the read accepts: no `..`, and a regular file or nothing.
  RemoveStaleEnvTemporaryFiles(file.path);
  // The page's snapshot is out of date: the file changed after the page
  // read it, perhaps the very key it saves.
  if (edit.version &&
      *edit.version != EnvFileVersion(read->content.has_value(),
                                      read->content.value_or(std::string()))) {
    return base::unexpected(kEnvFileChangedText);
  }
  const std::optional<std::string_view> value =
      edit.value ? std::optional<std::string_view>(*edit.value) : std::nullopt;
  const std::string next =
      UpdateEnvContent(read->content.value_or(std::string()), edit.key, value);
  // A file the editor would then refuse to read is not written.
  if (next.size() > kMaxEnvFileBytes) {
    return base::unexpected(base::StrCat(
        {"failed to replace ", file.path.value(), ": over 1 MiB"}));
  }
  // Nor is a value the backend would skip (X3 s6 r1 I1). ParseEnvFile reads
  // the new file as dotenvy does: every entry up to and including the
  // edited one must load, and the edited key must read back as given, with
  // nothing expanded. An earlier entry dotenvy fails (a quote left open, an
  // unquoted space, an unknown escape) stops it before the value.
  if (value) {
    const EnvFileRead loaded = ParseEnvFile(next);
    const auto found = loaded.values.find(edit.key);
    if (found == loaded.values.end() || found->second != *value ||
        loaded.expanded.contains(edit.key)) {
      return base::unexpected(kEnvSaveWontLoadText);
    }
  }
  base::expected<void, std::string> written =
      ReplaceEnvFileIfUnchanged(file.path, next, *read, before_check);
  if (!written.has_value()) {
    return base::unexpected(std::move(written.error()));
  }
  return SnapshotOf(file);
}

}  // namespace

base::expected<std::map<std::string, std::string>, std::string>
ReadConnectRouteEnv(const base::FilePath& root) {
  constexpr std::string_view kKeys[] = {
      "MAGICIAN_TUNNEL_ZONE", "MAGICIAN_CONNECT_HOST", "MAGICIAN_IOS_HOST",
      "MAGICIAN_CONNECT_LOCAL_API_PORT", "MAGICIAN_CONNECT_CONTAINER_API_PORT",
      kConnectBackendKey, kConnectRemoteKey, "MAGICIAN_TUNNEL_MODE",
      "CLOUDFLARE_API_TOKEN", "CF_API_TOKEN", "CLOUDFLARED_TOKEN"};
  std::map<std::string, std::string> values;
  for (const char* name : {".env.development", ".env"}) {
    auto file = ReadEnvFileLossy(root.AppendASCII(name));
    if (!file) {
      return base::unexpected("Could not read the local runtime environment.");
    }
    if (!file->content) {
      continue;
    }
    const EnvFileRead parsed = ParseEnvFile(*file->content);
    for (const auto key : kKeys) {
      std::string lookup(key);
      const auto found = parsed.values.find(lookup);
      if (found != parsed.values.end() && !found->second.empty() &&
          !parsed.expanded.contains(lookup)) {
        values.try_emplace(std::move(lookup), found->second);
      }
    }
  }
  auto env = base::Environment::Create();
  for (const auto key : kKeys) {
    if (auto value = env->GetVar(std::string(key)); value) {
      std::string trimmed(base::TrimWhitespaceASCII(*value, base::TRIM_ALL));
      if (trimmed.empty()) {
        continue;
      }
      // The browser process keeps its launch environment. Prefer the saved
      // selection for these two keys so a completed switch survives refresh.
      if (key == kConnectBackendKey || key == kConnectRemoteKey) {
        values.try_emplace(std::string(key), std::move(trimmed));
      } else {
        values.insert_or_assign(std::string(key), std::move(trimmed));
      }
    }
  }
  return values;
}

base::expected<ConnectRouteCommit, std::string> PrepareConnectRouteEnv(
    const base::FilePath& root,
    std::string_view backend,
    const std::optional<std::string>& remote) {
  struct Edit {
    base::FilePath path;
    EnvFileState before;
    std::string after;
  };
  std::vector<Edit> edits;
  for (const char* name : {".env", ".env.development"}) {
    auto path = root.AppendASCII(name);
    auto file = ReadEnvFileLossy(path);
    if (!file) {
      return base::unexpected("Could not read both runtime environment files.");
    }
    auto after = UpdateEnvContent(file->content.value_or(std::string()),
                                  kConnectBackendKey, backend);
    if (remote) {
      after = UpdateEnvContent(after, kConnectRemoteKey, *remote);
    }
    if (after.size() > kMaxEnvFileBytes) {
      return base::unexpected("The runtime environment edit is too large.");
    }
    const auto parsed = ParseEnvFile(after);
    const auto matches = [&](const char* key, std::string_view value) {
      const auto found = parsed.values.find(key);
      return found != parsed.values.end() && found->second == value &&
             !parsed.expanded.contains(key);
    };
    if (parsed.stops || !matches(kConnectBackendKey, backend) ||
        (remote && !matches(kConnectRemoteKey, *remote))) {
      return base::unexpected("Could not prepare both runtime environment edits.");
    }
    edits.push_back({std::move(path), std::move(*file), std::move(after)});
  }
  return base::BindOnce(
      [](std::vector<Edit> edits) -> base::expected<void, std::string> {
        for (const auto& edit : edits) {
          const auto now = ReadEnvFileLossy(edit.path);
          if (!now || !SameEnvFile(edit.before, *now)) {
            return base::unexpected(
                "The public route changed, but the local environment changed "
                "during the switch. Apply the route again to save it.");
          }
        }
        for (const auto& edit : edits) {
          if (edit.before.content == edit.after) {
            continue;
          }
          if (!ReplaceEnvFileIfUnchanged(edit.path, edit.after, edit.before,
                                         [] {})) {
            return base::unexpected(
                "The public route changed, but the selection could not be "
                "saved to both runtime environment files. Apply it again.");
          }
        }
        return base::ok();
      },
      std::move(edits));
}

EnvValueEdit::EnvValueEdit() = default;
EnvValueEdit::EnvValueEdit(const EnvValueEdit&) = default;
EnvValueEdit::EnvValueEdit(EnvValueEdit&&) = default;
EnvValueEdit& EnvValueEdit::operator=(const EnvValueEdit&) = default;
EnvValueEdit& EnvValueEdit::operator=(EnvValueEdit&&) = default;
EnvValueEdit::~EnvValueEdit() = default;

base::expected<ActiveEnvFile, std::string> ResolveEnvFile(
    EnvLookup get_env,
    const RuntimeConfig& config,
    const base::FilePath& home) {
  // env_file_override_active and active_env_file's override.
  if (const std::optional<std::string> path = get_env(kEnvFileOverrideVar)) {
    const std::string_view trimmed =
        base::TrimWhitespaceASCII(*path, base::TRIM_ALL);
    if (!trimmed.empty()) {
      return ActiveEnvFile{"override", base::FilePath(trimmed)};
    }
  }
  // Tauri's ENGINE_IS_REMOTE is config.is_remote_engine() as last applied.
  if (IsRemoteEngine(config)) {
    return base::unexpected(kEngineOwnedEnvFileText);
  }
  const bool development = get_env("TAURI_DEBUG").has_value();
  const base::FilePath root =
      RuntimeRootDir(get_env, config, home, SupportDirectory(home));
  return ActiveEnvFile{development ? "development" : "production",
                       root.Append(development ? ".env.development" : ".env")};
}

base::expected<ActiveEnvFile, std::string> ResolveSystemEnvFile(
    const RuntimeConfig& config,
    const base::FilePath& home) {
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  return ResolveEnvFile(
      [&env](std::string_view key) {
        // GetVar takes a cstring_view, which needs a NUL-terminated string.
        return env->GetVar(std::string(key));
      },
      config, home);
}

bool IsValidEnvKey(std::string_view key) {
  if (key.empty() || (key.front() != '_' && !base::IsAsciiAlpha(key.front()))) {
    return false;
  }
  return std::ranges::all_of(key.substr(1), [](char ch) {
    return ch == '_' || base::IsAsciiAlphaNumeric(ch);
  });
}

bool IsServerSetupEnvKey(std::string_view key) {
  return std::ranges::any_of(kServerSetupKeyPrefixes,
                             [key](std::string_view prefix) {
                               return base::StartsWith(
                                   key, prefix,
                                   base::CompareCase::INSENSITIVE_ASCII);
                             }) ||
         std::ranges::any_of(kServerSetupKeys, [key](std::string_view name) {
           return base::EqualsCaseInsensitiveASCII(key, name);
         });
}

bool IsSecretEnvKey(std::string_view key) {
  const std::optional<size_t> rank = KnownRank(key);
  return !rank || kKnownEnvKeys[*rank].secret;
}

EnvFileRead::EnvFileRead() = default;
EnvFileRead::EnvFileRead(const EnvFileRead&) = default;
EnvFileRead::EnvFileRead(EnvFileRead&&) = default;
EnvFileRead& EnvFileRead::operator=(const EnvFileRead&) = default;
EnvFileRead& EnvFileRead::operator=(EnvFileRead&&) = default;
EnvFileRead::~EnvFileRead() = default;

EnvFileRead ParseEnvFile(std::string_view content) {
  EnvFileRead read;
  for (const EnvEntry& entry : EnvEntries(content)) {
    const DotenvLine line = ParseDotenvLine(entry.text);
    if (!read.stops) {
      if (entry.complete && line.blank) {
        continue;
      }
      // An entry the file ends inside fails (iter.rs:136-141), and so does
      // one parse_line refuses. A NUL in a value makes the backend's
      // set_var panic.
      if (entry.complete && line.key && line.value &&
          line.value->text.find('\0') == std::string::npos) {
        // The first assignment of a key is the one set (iter.rs:34-36).
        const auto [kept, inserted] =
            read.values.try_emplace(std::string(*line.key), line.value->text);
        if (inserted && line.value->expanded) {
          read.expanded.insert(kept->first);
        }
        continue;
      }
      // Iter::load stops here: `item?` (iter.rs:33).
      read.stops = true;
    }
    if (line.key && !read.values.contains(std::string(*line.key))) {
      read.skipped.emplace(*line.key);
    }
  }
  return read;
}

std::string UpdateEnvContent(std::string_view content,
                             std::string_view key,
                             std::optional<std::string_view> value) {
  std::vector<std::string> lines;
  bool updated = false;
  // Where the entries still to edit start in `content`.
  size_t from = 0;
  bool reread = true;
  while (reread) {
    reread = false;
    for (const EnvEntry& entry : EnvEntriesFrom(content, from)) {
      // An entry of `key` goes as a whole, every line of it, whether or not
      // dotenvy reads its value. Its key is the one parse_line reads.
      if (ParseDotenvLine(entry.text).key == key) {
        if (value && !updated) {
          lines.push_back(RenderEnvAssignment(key, *value));
          updated = true;
        }
        // Of one the file ends inside, only the first line goes (X3
        // x3fix-eacces r1 m6): the lines its open quote swallowed may hold
        // other keys the user typed. They are kept as every other line is,
        // and read again as entries of their own, as dotenvy will read them
        // once the first line is replaced or gone. Only the last entry can
        // be open, so nothing follows it here.
        if (!entry.complete && entry.second_line_at > from) {
          from = entry.second_line_at;
          reread = true;
        }
        continue;
      }
      for (std::string_view line : entry.lines) {
        lines.emplace_back(line);
      }
    }
  }
  if (value && !updated) {
    if (!lines.empty() &&
        !base::TrimWhitespaceASCII(lines.back(), base::TRIM_ALL).empty()) {
      lines.emplace_back();
    }
    if (std::ranges::none_of(lines, [](const std::string& line) {
          return base::TrimWhitespaceASCII(line, base::TRIM_ALL) ==
                 kAddedByMarker;
        })) {
      lines.emplace_back(kAddedByMarker);
    }
    lines.push_back(RenderEnvAssignment(key, *value));
  }
  std::string next = base::JoinString(lines, "\n");
  if (!next.empty()) {
    next.push_back('\n');
  }
  return next;
}

std::string ValuePreview(std::string_view value, bool secret, bool present) {
  if (!present) {
    return "Not set";
  }
  if (value.empty()) {
    return "Empty";
  }
  if (!secret) {
    return std::string(value);
  }
  // Tauri adds the value's last four characters, and so the whole of a
  // short value. The browser never sends any part of a secret to a page
  // (C1), nor its length: the mask alone.
  return kSecretMask;
}

base::DictValue EnvSnapshotValue(const ActiveEnvFile& file,
                                 bool exists,
                                 std::string_view content) {
  const EnvFileRead read = ParseEnvFile(content);
  const std::map<std::string, std::string>& values = read.values;
  std::set<std::string> keys;
  for (const KnownEnvKey& known : kKnownEnvKeys) {
    keys.emplace(known.key);
  }
  for (const auto& assignment : values) {
    // The server setup's keys get no row at all.
    if (!IsServerSetupEnvKey(assignment.first)) {
      keys.insert(assignment.first);
    }
  }
  for (const std::string& skipped : read.skipped) {
    if (!IsServerSetupEnvKey(skipped)) {
      keys.insert(skipped);
    }
  }

  struct Row {
    size_t rank;
    std::string_view category;
    std::string_view key;
  };
  std::vector<Row> rows;
  for (const std::string& key : keys) {
    const std::optional<size_t> rank = KnownRank(key);
    rows.push_back({rank.value_or(std::numeric_limits<size_t>::max()),
                    rank ? kKnownEnvKeys[*rank].category : "Advanced", key});
  }
  // Known rank, then category, then key (env_file.rs:177-184).
  std::ranges::sort(rows, [](const Row& left, const Row& right) {
    return std::tie(left.rank, left.category, left.key) <
           std::tie(right.rank, right.category, right.key);
  });

  base::ListValue entries;
  for (const Row& row : rows) {
    const std::optional<size_t> rank = KnownRank(row.key);
    const std::string key(row.key);
    const auto found = values.find(key);
    // A key the file assigns where dotenvy no longer reads (X3 s6 r1 I1):
    // the backend skips it. No part of its value is read or sent.
    const bool skipped = read.skipped.contains(key);
    const bool loaded = found != values.end();
    const std::string_view value =
        loaded ? std::string_view(found->second) : std::string_view();
    // A value over several lines, or with another control byte, is masked
    // whatever its key: none of the keys sent whole holds one, and lines
    // a quote left open by mistake take in may be other keys' secrets. So
    // is one dotenvy fills from the backend's environment.
    const bool secret = skipped || IsSecretEnvKey(row.key) ||
                        std::ranges::any_of(value, IsControlByte) ||
                        read.expanded.contains(key);
    const bool present = loaded || skipped;
    base::DictValue entry;
    entry.Set("key", row.key);
    entry.Set("label", rank ? kKnownEnvKeys[*rank].label : row.key);
    entry.Set("category", row.category);
    entry.Set("description", rank ? kKnownEnvKeys[*rank].description
                                  : "Custom environment variable.");
    entry.Set("known", rank.has_value());
    entry.Set("secret", secret);
    entry.Set("present", present);
    entry.Set("empty", loaded && value.empty());
    entry.Set("value_preview", skipped ? std::string(kWontLoadPreview)
                                       : ValuePreview(value, secret, present));
    // False only for a key the file assigns that the backend skips.
    entry.Set("loads", !skipped);
    // Every known key, and any other (env_file.rs:171).
    entry.Set("requires_restart", true);
    const std::optional<std::string_view> config_path = ConfigPathFor(row.key);
    entry.Set("config_path",
              config_path ? base::Value(*config_path) : base::Value());
    entries.Append(std::move(entry));
  }

  base::DictValue snapshot;
  snapshot.Set("mode", file.mode);
  snapshot.Set("path", file.path.value());
  snapshot.Set("exists", exists);
  snapshot.Set("entries", std::move(entries));
  snapshot.Set("restart_required", true);
  // Whether the backend reads the whole file, and if not, a fixed text that
  // names no line and no value.
  snapshot.Set("loads", !read.stops);
  snapshot.Set("load_warning",
               read.stops ? base::Value(kEnvFileStopsText) : base::Value());
  snapshot.Set("version", EnvFileVersion(exists, content));
  return snapshot;
}

std::optional<EnvValueEdit> ParseSaveEnvironmentValueArgs(
    const base::Value* args) {
  if (!args || !args->is_dict() || args->GetDict().size() != 1) {
    return std::nullopt;
  }
  const base::DictValue* request = args->GetDict().FindDict("request");
  if (!request) {
    return std::nullopt;
  }
  const std::string* key = request->FindString("key");
  if (!key || !IsValidEnvKey(*key) || IsServerSetupEnvKey(*key)) {
    return std::nullopt;
  }
  EnvValueEdit edit;
  edit.key = *key;
  size_t fields = 1;
  if (const base::Value* value = request->Find("value")) {
    ++fields;
    if (value->is_string()) {
      if (!IsSavableEnvValue(value->GetString())) {
        return std::nullopt;
      }
      edit.value = value->GetString();
    } else if (!value->is_none()) {
      return std::nullopt;
    }
  }
  if (const base::Value* version = request->Find("version")) {
    ++fields;
    if (!version->is_string() || !IsEnvFileVersion(version->GetString())) {
      return std::nullopt;
    }
    edit.version = version->GetString();
  }
  if (request->size() != fields) {
    return std::nullopt;
  }
  return edit;
}

base::expected<base::DictValue, std::string> ReadEnvSnapshot(
    const ActiveEnvFile& file) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  return SnapshotOf(file);
}

base::expected<base::DictValue, std::string> SaveEnvValue(
    const ActiveEnvFile& file,
    const EnvValueEdit& edit) {
  return SaveEnvValueChecked(file, edit, [] {});
}

base::expected<base::DictValue, std::string> SaveEnvValueForTesting(
    const ActiveEnvFile& file,
    const EnvValueEdit& edit,
    base::FunctionRef<void()> before_check) {
  return SaveEnvValueChecked(file, edit, before_check);
}

}  // namespace magican::runtime
