// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_ENV_FILE_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_ENV_FILE_H_

#include <stddef.h>

#include <map>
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
// but those of the known keys that are not secret (IsSecretEnvKey,
// ValuePreview). reveal_environment_value, which answers one value whole, is
// not ported: it is a question for C1. Nothing here logs.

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
// names starting CLOUDFLARE_, CLOUDFLARED_, CF_ACCESS_, MAGICIAN_CF_,
// MAGICIAN_TUNNEL_ or MAGICIAN_CONNECT_, ignoring ASCII case. The snapshot
// leaves them out, a save of one is refused, and an edit of any other key
// keeps their lines as they are.
bool IsServerSetupEnvKey(std::string_view key);

// parse_env_values (env_file.rs:255-263): `KEY=value` and `export
// KEY=value` lines; the last assignment of a key wins.
std::map<std::string, std::string> ParseEnvValues(std::string_view content);

// update_env_content (env_file.rs:265-298): the first assignment of `key`
// becomes `value` and later ones go; a new key is appended under Tauri's
// marker. A nullopt `value` removes every assignment of `key`. A value with
// a `$` and no `'` is single-quoted, so dotenvy does not expand it; Tauri
// double-quotes it.
std::string UpdateEnvContent(std::string_view content,
                             std::string_view key,
                             std::optional<std::string_view> value);

// value_preview (env_file.rs:378-397): "Not set", "Empty", the value of a
// key that is not secret, else four bullets only. Tauri adds a secret's last
// four characters; the browser sends no part of a secret and not its length.
std::string ValuePreview(std::string_view value, bool secret, bool present);

// EnvSnapshot as Tauri serialises it (environment_snapshot,
// env_file.rs:131-193): every known key and every key `content` sets, but
// never a server setup key (IsServerSetupEnvKey).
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
};

// Exactly {"request": {"key": <IsValidEnvKey>, "value": <string or null>}},
// "value" optional (Settings.svelte:1171,1190,1217). A server setup key
// (IsServerSetupEnvKey), a value over kMaxEnvValueBytes and a value with a
// control character (0x00-0x1F, TAB, CR and LF among them, or 0x7F) are
// refused: dotenvy, the backend's loader, cannot read TAB or CR as written,
// and a NUL crashes the backend. Anything else is nullopt.
std::optional<EnvValueEdit> ParseSaveEnvironmentValueArgs(
    const base::Value* args);

// get_environment_snapshot's read (env_file.rs:57-61,131-193). A missing
// file reads as empty. Blocking.
base::expected<base::DictValue, std::string> ReadEnvSnapshot(
    const ActiveEnvFile& file);

// save_environment_value's edit (env_file.rs:77-86): read, update, write
// atomically, then the new snapshot. An invalid or server setup key is
// refused before the file is read, and an edit that would make the file
// larger than the editor reads (1 MiB) is refused before it is written.
// Blocking.
base::expected<base::DictValue, std::string> SaveEnvValue(
    const ActiveEnvFile& file,
    const EnvValueEdit& edit);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_ENV_FILE_H_
