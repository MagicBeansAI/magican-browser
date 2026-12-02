// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_ENV_FILE_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_ENV_FILE_H_

#include <stddef.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "base/values.h"

namespace magican::runtime {

struct RuntimeConfig;

// Desktop's local env editor, Settings > Environment (env_file.rs, P2-02
// slice 6): the runtime .env the backend reads. Its values may be provider
// keys. A page gets only Tauri's snapshot, whose previews mask every value
// but those of the known keys that are not secret (IsSecretEnvKey).
// reveal_environment_value, which answers one value whole, is not ported: it
// is a question for C1. Nothing here logs. The functions that answer raw
// values, the preview among them, are in env_file_internal.h, which only
// :core and its unit tests may include.

// env_file.rs:7.
inline constexpr char kEnvFileOverrideVar[] = "MAGICIAN_DESKTOP_ENV_FILE";

// The largest value a save takes, in bytes; Tauri has no limit. The longest
// real values (a 4096-bit PEM key is about 3.3 KiB, a service account's JSON
// about 2.4 KiB) fit many times over, and fifteen values this size still
// fit the 1 MiB the editor reads. Without it, one save could write a file
// that no later snapshot or save reads (self review r1 m1).
inline constexpr size_t kMaxEnvValueBytes = 64 * 1024;

// refuse_engine_owned_filesystem("read or write") (engine_roots/mod.rs:
// 99-107), Tauri's text.
inline constexpr char kEngineOwnedEnvFileText[] =
    "Engine is remote; this desktop cannot read or write engine-owned files "
    "at MAGICIAN_ROOT_DIR. Use the engine API.";

// The backend's loader, dotenvy, stops reading the file at the first entry
// it cannot parse, and skips every entry from there on (X3 s6 r1 I1). The
// snapshot's file-level warning, the preview of a key it skips, and a
// save's refusal when the backend would skip the saved value. Fixed texts:
// no line, key or value is named.
inline constexpr char kEnvFileStopsText[] =
    "Magician stops reading this file at a line it can't parse, so the "
    "values marked as not loading are skipped. Fix that line, then restart.";
inline constexpr char kWontLoadPreview[] = "Won't load";
inline constexpr char kEnvSaveWontLoadText[] =
    "Nothing was saved: Magician stops reading the environment file at an "
    "earlier line, so it would skip this value. Fix that line first.";

// A save's refusal when the file changed between its read and its write
// (X3 s6 r1 I2). Nothing was written.
inline constexpr char kEnvFileChangedText[] =
    "The environment file changed while saving. Reload and try again.";

// The file the editor reads and writes (active_env_file, env_file.rs:
// 208-232).
struct ActiveEnvFile {
  // "override", "development" or "production".
  std::string mode;
  base::FilePath path;
};

using EnvLookup =
    base::FunctionRef<std::optional<std::string>(std::string_view)>;

// The active file, or Tauri's refusal (refuse_engine_owned_env_file,
// env_file.rs:195-206). MAGICIAN_DESKTOP_ENV_FILE, trimmed and not empty, is
// the file ("override") and is never refused. Otherwise a remote engine
// (IsRemoteEngine) is refused, and the file is <runtime root>/.env
// ("production"), or .env.development ("development") while TAURI_DEBUG is
// set. The runtime root is RuntimeRootDir's (runtime_paths.rs:24-45). Tauri
// also picks .env.development in its own debug builds; no browser build
// does.
base::expected<ActiveEnvFile, std::string> ResolveEnvFile(
    EnvLookup get_env,
    const RuntimeConfig& config,
    const base::FilePath& home);

// ResolveEnvFile with the process environment.
base::expected<ActiveEnvFile, std::string> ResolveSystemEnvFile(
    const RuntimeConfig& config,
    const base::FilePath& home);

// is_valid_env_key (env_file.rs:407-414): [A-Za-z_][A-Za-z0-9_]*.
bool IsValidEnvKey(std::string_view key);

// Whether the snapshot masks `key`'s value. A known key is secret as Tauri's
// table says (known_env_keys, env_file.rs:458-801). Any other key is secret:
// Tauri guesses from the name (looks_like_secret_key, :416-425), which lets
// credentials and personal data such as CF_ACCESS_CLIENT_ID, a webhook URL
// or an email list through whole. Only the table's non-secret keys are sent
// whole.
bool IsSecretEnvKey(std::string_view key);

// The server setup's keys, which the client never holds (C1, 2 Dec 16:40):
// names starting CLOUDFLARE_, CLOUDFLARED_, CF_ (CF_ACCESS_CLIENT_ID and the
// aliases CF_API_TOKEN and CF_ACCOUNT_ID), MAGICIAN_CF_, MAGICIAN_TUNNEL_ or
// MAGICIAN_CONNECT_, ignoring ASCII case; no key of Tauri's table starts
// with one. Also the exact names MAGICIAN_IOS_HOST, MAGICIAN_WEBHOOK_HOST,
// MAGICIAN_UI_HOST, MAGICIAN_MOBILE_PUBLIC_ORIGIN, MAGICIAN_UI_ACCESS_EMAILS
// and MAGICIAN_ENABLE_FUNNEL, ignoring ASCII case (P4-setup-split): never a
// longer name that starts with one. The snapshot leaves them out, a save of
// one is refused, and an edit of any other key keeps their lines as they
// are.
bool IsServerSetupEnvKey(std::string_view key);

// EnvSnapshot as Tauri serialises it (environment_snapshot,
// env_file.rs:131-193): every known key and every key `content` assigns,
// but never a server setup key (IsServerSetupEnvKey). The file is read as
// the backend's loader, dotenvy 0.15.7, reads it (X3 s6 r1 I1): its line
// grouping, so no line inside a multi-line value is ever read as a key, and
// its parser for keys and values, which replaces Tauri's. A value over
// several lines, with another control byte, or with a substitution
// (`$NAME`, filled from the backend's environment) is secret and masked
// whatever its key. dotenvy stops at the first entry it fails: then the
// snapshot's "loads" is false and "load_warning" is kEnvFileStopsText (else
// true and null), and every key assigned at or after that entry, and not
// set before it, is "present" with "loads": false, "secret": true, "empty":
// false and the preview kWontLoadPreview. Every other row has "loads":
// true. "version" is an opaque token for the file's text (64 lowercase hex
// digits, an HMAC under a key drawn at random once per browser process); a
// page may send it back with a save (EnvValueEdit::version).
base::DictValue EnvSnapshotValue(const ActiveEnvFile& file,
                                 bool exists,
                                 std::string_view content);

// save_environment_value's request (SaveEnvValueRequest, env_file.rs:41-45).
struct EnvValueEdit {
  EnvValueEdit();
  EnvValueEdit(const EnvValueEdit&);
  EnvValueEdit(EnvValueEdit&&);
  EnvValueEdit& operator=(const EnvValueEdit&);
  EnvValueEdit& operator=(EnvValueEdit&&);
  ~EnvValueEdit();

  std::string key;
  // Unset removes the key (Settings.svelte:1190).
  std::optional<std::string> value;
  // The "version" of the snapshot the page edited from, when it sends one
  // (X3 s6 r1 I2). Optional, so a page that does not know it still saves.
  // When set and the file's text is no longer that version, the save
  // writes nothing and answers kEnvFileChangedText.
  std::optional<std::string> version;
};

// Exactly {"request": {"key": <IsValidEnvKey>, "value": <string or null>,
// "version": <string>}}, "value" and "version" optional
// (Settings.svelte:1171,1190,1217; "version" is the snapshot's, 64 lowercase
// hex digits, and no current page sends it). Refused: a server setup
// key (IsServerSetupEnvKey); a value over kMaxEnvValueBytes; a value with a
// control character (0x00-0x1F, TAB, CR and LF among them, or 0x7F), since
// dotenvy, the backend's loader, cannot read TAB or CR as written and a NUL
// crashes the backend; and a value with a `$` that also has a `'` or ends in
// an odd run of `\`, which dotenvy would not read back as written. A refused
// or malformed request is nullopt.
std::optional<EnvValueEdit> ParseSaveEnvironmentValueArgs(
    const base::Value* args);

// get_environment_snapshot's read (env_file.rs:57-61,131-193). A missing
// file reads as empty. Only a regular file is read: a link, a FIFO or a
// folder at the path is refused, and so is a save to it. Blocking.
base::expected<base::DictValue, std::string> ReadEnvSnapshot(
    const ActiveEnvFile& file);

// save_environment_value's edit (env_file.rs:77-86): read, update, write
// atomically, then the new snapshot. An invalid or server setup key, and a
// value ParseSaveEnvironmentValueArgs would refuse, are refused before the
// file is read. An edit that would make the file larger than the editor
// reads (1 MiB) is refused before it is written. So is a value the backend
// would skip (X3 s6 r1 I1): unless the new file, read as dotenvy reads it,
// loads every entry up to and including the edited key and sets it to the
// value as given, the answer is kEnvSaveWontLoadText. A removal is not
// checked: it sets nothing. The write is a compare-and-swap (X3 s6 r1 I2):
// right before the new file is renamed over the old one, the file is read
// again, and unless its device, inode, size, modification time, mode and
// SHA-256 are those of the first read (or nothing is at the path both
// times), nothing is written and the answer is kEnvFileChangedText. So an
// edit that Magican Desktop or another browser saves before that second
// read is never lost to this save; one saved after it and before the
// rename still can be, as no lock is shared with Desktop. A save with an
// EnvValueEdit::version is refused the same way, before anything is written,
// when the file's text at the first read is no longer that version. Blocking.
base::expected<base::DictValue, std::string> SaveEnvValue(
    const ActiveEnvFile& file,
    const EnvValueEdit& edit);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_ENV_FILE_H_
