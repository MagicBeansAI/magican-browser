// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/env_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/stat.h>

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
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/threading/scoped_blocking_call.h"
#include "chrome/browser/magican/runtime/env_file_internal.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/runtime/setup_plan.h"

namespace magican::runtime {
namespace {

// ADDED_BY_MARKER (env_file.rs:8).
constexpr char kAddedByMarker[] = "# Added by Magican Desktop";

// value_preview's mask (env_file.rs:396): four U+2022 BULLETs, in UTF-8.
// The whole preview of a secret, whatever its size.
constexpr char kSecretMask[] =
    "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2";

constexpr std::string_view kExportPrefix = "export ";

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
// of its bytes would, except White_Space, which is taken whole.
QuoteState EvalEndState(QuoteState state, std::string_view line) {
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

// Whether `line` is, after White_Space, a `#` (iter.rs:144-148).
bool IsCommentLine(std::string_view line) {
  while (const size_t size = WhiteSpaceSize(line)) {
    line.remove_prefix(size);
  }
  return line.starts_with('#');
}

// One entry of the file as dotenvy's line reader groups lines
// (QuotedLines, iter.rs:125-179): a physical line, and the lines after it
// while it leaves a quote open.
struct EnvEntry {
  // Each without its line break, as str::lines gives them: split at LF,
  // dropping a CR right before it; a final LF ends the last line without
  // starting another.
  std::vector<std::string_view> lines;
  // False when the file ends inside the entry: a quote left open, or a
  // last line without a line break that leaves eval_end_state in Escape
  // or WhiteSpace, as one ending in an odd run of `\` or of whitespace
  // does. dotenvy fails such an entry and sets nothing of it
  // (iter.rs:136-141). Only the last entry can be.
  bool complete = true;
};

// The file's entries, as dotenvy reads it: a leading UTF-8 byte order mark
// is skipped (iter.rs:58-66), a comment line is one entry whatever quotes it
// holds, and a line that begins inside an open quote belongs to the entry
// before it, so it is never read as a key.
std::vector<EnvEntry> EnvEntries(std::string_view content) {
  constexpr std::string_view kByteOrderMark = "\xEF\xBB\xBF";
  std::vector<EnvEntry> entries;
  QuoteState state = QuoteState::kComplete;
  while (!content.empty()) {
    const size_t end = content.find('\n');
    // The physical line with its line break: what dotenvy reads.
    std::string_view read = content.substr(
        0, end == std::string_view::npos ? content.size() : end + 1);
    content.remove_prefix(read.size());
    std::string_view line = read;
    if (line.ends_with('\n')) {
      line.remove_suffix(1);
      if (line.ends_with('\r')) {
        line.remove_suffix(1);
      }
    }
    if (entries.empty() && read.starts_with(kByteOrderMark)) {
      read.remove_prefix(kByteOrderMark.size());
    }
    if (state != QuoteState::kComplete) {
      entries.back().lines.push_back(line);
    } else {
      entries.emplace_back();
      entries.back().lines.push_back(line);
      if (IsCommentLine(read)) {
        continue;
      }
    }
    state = EvalEndState(state, read);
    if (state == QuoteState::kComment) {
      state = QuoteState::kComplete;
    }
    entries.back().complete = state == QuoteState::kComplete;
  }
  return entries;
}

// parse_env_assignment (env_file.rs:300-313): the key and the raw value.
std::optional<std::pair<std::string_view, std::string_view>> ParseEnvAssignment(
    std::string_view line) {
  std::string_view trimmed =
      base::TrimWhitespaceASCII(line, base::TRIM_LEADING);
  if (trimmed.empty() || trimmed.starts_with('#')) {
    return std::nullopt;
  }
  if (trimmed.starts_with(kExportPrefix)) {
    trimmed.remove_prefix(kExportPrefix.size());
  }
  const size_t equals = trimmed.find('=');
  if (equals == std::string_view::npos) {
    return std::nullopt;
  }
  const std::string_view key =
      base::TrimWhitespaceASCII(trimmed.substr(0, equals), base::TRIM_ALL);
  if (!IsValidEnvKey(key)) {
    return std::nullopt;
  }
  return std::make_pair(key,
                        base::TrimWhitespaceASCII(trimmed.substr(equals + 1),
                                                  base::TRIM_LEADING));
}

// unescape_double_quoted (env_file.rs:329-351).
std::string UnescapeDoubleQuoted(std::string_view value) {
  std::string output;
  for (size_t i = 0; i < value.size(); ++i) {
    if (value[i] != '\\') {
      output.push_back(value[i]);
      continue;
    }
    if (i + 1 == value.size()) {
      output.push_back('\\');
      break;
    }
    const char next = value[++i];
    switch (next) {
      case 'n':
        output.push_back('\n');
        break;
      case 'r':
        output.push_back('\r');
        break;
      case 't':
        output.push_back('\t');
        break;
      case '"':
        output.push_back('"');
        break;
      case '\\':
        output.push_back('\\');
        break;
      default:
        output.push_back('\\');
        output.push_back(next);
        break;
    }
  }
  return output;
}

// parse_env_value (env_file.rs:315-327).
std::string ParseEnvValue(std::string_view raw) {
  const std::string_view trimmed =
      base::TrimWhitespaceASCII(raw, base::TRIM_ALL);
  if (trimmed.size() >= 2) {
    const std::string_view inner = trimmed.substr(1, trimmed.size() - 2);
    if (trimmed.front() == '\'' && trimmed.back() == '\'') {
      return std::string(inner);
    }
    if (trimmed.front() == '"' && trimmed.back() == '"') {
      return UnescapeDoubleQuoted(inner);
    }
  }
  return std::string(trimmed);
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
// quotes dotenvy, Tauri's parser and ParseEnvValue all read every character
// as it is. A value with both would keep Tauri's double quotes, which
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

// read_env_file_lossy (env_file.rs:234-240): the file's text, or nullopt
// when nothing is at `path`. Tauri's read_to_string also refuses text that
// is not UTF-8. Only a regular file is read, as port_check's ReadInfoPlist
// does: lstat must find one, and the file opened without following a link
// or waiting for a FIFO's writer must still be it. Anything else (a link,
// a FIFO, a folder) is refused with a fixed text, so a pool task or the
// lifecycle sequence never blocks on it (self review r1 m7). Tauri reads
// through a link.
base::expected<std::optional<std::string>, std::string> ReadEnvFileLossy(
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
      return std::optional<std::string>();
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
  return content;
}

// write_env_file_atomically (env_file.rs:242-253): the parent made, then a
// temporary file in it renamed over the file. An existing file's
// permissions are kept; a new one is 0600.
base::expected<void, std::string> WriteEnvFileAtomically(
    const base::FilePath& path,
    std::string_view content) {
  const base::FilePath parent = path.DirName();
  if (!base::CreateDirectory(parent)) {
    return base::unexpected(
        base::StrCat({"failed to create ", parent.value()}));
  }
  int mode = 0;
  const bool had_mode = base::GetPosixFilePermissions(path, &mode);
  if (!base::ImportantFileWriter::WriteFileAtomically(path, content)) {
    return base::unexpected(base::StrCat({"failed to replace ", path.value()}));
  }
  if (had_mode) {
    // On failure the file keeps the writer's 0600.
    base::SetPosixFilePermissions(path, mode & base::FILE_PERMISSION_MASK);
  }
  return base::ok();
}

base::expected<base::DictValue, std::string> SnapshotOf(
    const ActiveEnvFile& file) {
  base::expected<std::optional<std::string>, std::string> content =
      ReadEnvFileLossy(file.path);
  if (!content.has_value()) {
    return base::unexpected(std::move(content.error()));
  }
  // path.is_file(): only a regular file is read.
  return EnvSnapshotValue(file, content->has_value(),
                          content->value_or(std::string()));
}

}  // namespace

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

std::map<std::string, std::string> ParseEnvValues(std::string_view content) {
  std::map<std::string, std::string> values;
  for (const EnvEntry& entry : EnvEntries(content)) {
    // dotenvy sets nothing of an entry the file ends inside.
    if (!entry.complete) {
      continue;
    }
    const auto assignment = ParseEnvAssignment(entry.lines.front());
    if (!assignment) {
      continue;
    }
    // The value runs on over the entry's other lines.
    std::string raw(assignment->second);
    for (std::string_view line : base::span(entry.lines).subspan(1u)) {
      raw.push_back('\n');
      raw.append(line);
    }
    values.insert_or_assign(std::string(assignment->first), ParseEnvValue(raw));
  }
  return values;
}

std::string UpdateEnvContent(std::string_view content,
                             std::string_view key,
                             std::optional<std::string_view> value) {
  std::vector<std::string> lines;
  bool updated = false;
  for (const EnvEntry& entry : EnvEntries(content)) {
    // An entry of `key` goes as a whole, every line of it; one the file
    // ends inside too, as it is that key's (failed) value.
    const auto assignment = ParseEnvAssignment(entry.lines.front());
    if (assignment && assignment->first == key) {
      if (value && !updated) {
        lines.push_back(RenderEnvAssignment(key, *value));
        updated = true;
      }
      continue;
    }
    for (std::string_view line : entry.lines) {
      lines.emplace_back(line);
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
  const std::map<std::string, std::string> values = ParseEnvValues(content);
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
    const auto found = values.find(std::string(row.key));
    const bool present = found != values.end();
    const std::string_view value =
        present ? std::string_view(found->second) : std::string_view();
    // A value over several lines, or with another control byte, is masked
    // whatever its key: none of the keys sent whole holds one, and lines
    // a quote left open by mistake take in may be other keys' secrets.
    const bool secret =
        IsSecretEnvKey(row.key) || std::ranges::any_of(value, IsControlByte);
    base::DictValue entry;
    entry.Set("key", row.key);
    entry.Set("label", rank ? kKnownEnvKeys[*rank].label : row.key);
    entry.Set("category", row.category);
    entry.Set("description", rank ? kKnownEnvKeys[*rank].description
                                  : "Custom environment variable.");
    entry.Set("known", rank.has_value());
    entry.Set("secret", secret);
    entry.Set("present", present);
    entry.Set("empty", present && value.empty());
    entry.Set("value_preview", ValuePreview(value, secret, present));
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
  // ParseSaveEnvironmentValueArgs refuses these before the click; an edit
  // built any other way is refused here, before the file is read.
  if (!IsValidEnvKey(edit.key) || IsServerSetupEnvKey(edit.key)) {
    return base::unexpected(kKeyNotEditableText);
  }
  if (edit.value && !IsSavableEnvValue(*edit.value)) {
    return base::unexpected(kValueNotSavableText);
  }
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  base::expected<std::optional<std::string>, std::string> content =
      ReadEnvFileLossy(file.path);
  if (!content.has_value()) {
    return base::unexpected(std::move(content.error()));
  }
  const std::optional<std::string_view> value =
      edit.value ? std::optional<std::string_view>(*edit.value) : std::nullopt;
  const std::string next =
      UpdateEnvContent(content->value_or(std::string()), edit.key, value);
  // A file the editor would then refuse to read is not written.
  if (next.size() > kMaxEnvFileBytes) {
    return base::unexpected(base::StrCat(
        {"failed to replace ", file.path.value(), ": over 1 MiB"}));
  }
  // Nor is a value that would not load. ParseEnvValues groups lines as
  // dotenvy does, and a saved value always reads back unless a quote an
  // earlier entry leaves open to the end of the file takes in the appended
  // line, which dotenvy would then fail with it.
  if (value) {
    const std::map<std::string, std::string> values = ParseEnvValues(next);
    const auto found = values.find(edit.key);
    if (found == values.end() || found->second != *value) {
      return base::unexpected(
          base::StrCat({"failed to replace ", file.path.value(),
                        ": an earlier line leaves a quote open"}));
    }
  }
  base::expected<void, std::string> written =
      WriteEnvFileAtomically(file.path, next);
  if (!written.has_value()) {
    return base::unexpected(std::move(written.error()));
  }
  return SnapshotOf(file);
}

}  // namespace magican::runtime
