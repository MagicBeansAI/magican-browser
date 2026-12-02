// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_API_KEYS_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_API_KEYS_H_

#include <stddef.h>

#include <string>
#include <string_view>
#include <vector>

#include "base/types/expected.h"
#include "base/types/pass_key.h"

// The one named exception to "credentials never leave the browser" (C1,
// 2 Dec 07:20, plans/work/out/proposal-C2-p2-02-container-create.md):
// magician.toml's legacy [api_keys], read in process for the managed
// container's create and recreate only, as ContainerConfig::
// from_desktop_config does (container/mod.rs:126-137). The values reach the
// container CLI through a 0600 env-file (container_env_file.h), never argv.
// G2's ReadSettingsValue keeps refusing [api_keys] for everything else.
//
// No value is ever logged, and no error text here or in the create path
// quotes one. ContainerApiKeys has no stream operator and no string
// conversion; the only ways to a value are EnvFileContents() and Redact().
//
// Who can read the keys (self r1 I3), enforced at two levels:
//  - C++: ReadContainerApiKeys takes a base::PassKey that only
//    ContainerCreateKeyAccess (defined in container_create.cc, the create
//    path) and ContainerApiKeysTestAccess (container_api_keys_test_access.h,
//    in the testonly :unit_tests) can mint. Any other caller, in :core or
//    not, does not compile. A non-empty ContainerApiKeys exists only as the
//    reader's result.
//  - gn: this header is visible to :core and :unit_tests only, and :core's
//    public headers do not include it. The create functions that take a
//    ContainerApiKeys are in container_create_internal.h, which :core's
//    `public` list leaves out (friend :unit_tests). So :runtime (the
//    service, the WebUI handler, the host relay) can include neither.
namespace magican::runtime {

// The container's environment names (container/mod.rs:129-141).
inline constexpr char kOpenAiApiKeyEnv[] = "OPENAI_API_KEY";
inline constexpr char kAnthropicApiKeyEnv[] = "ANTHROPIC_API_KEY";

// What replaces a value in text the create path reports.
inline constexpr char kRedactedValue[] = "[redacted]";

// A set value shorter than this is a placeholder, not a provider key, and
// may match ordinary text. Redacting it would mangle that text and show
// where the value occurs, so a text it occurs in is withheld whole
// (kRedactionWithheld) instead.
inline constexpr size_t kMinRedactableApiKeyBytes = 8;
inline constexpr char kRedactionWithheld[] =
    "[details withheld: a magician.toml [api_keys] value is too short to "
    "redact]";

// One value's cap. Docker's env-file scanner stops at 64 KiB a line.
inline constexpr size_t kMaxContainerApiKeyBytes = 16 * 1024;

class ContainerApiKeys;
// The two holders of the reader's key (see above).
class ContainerCreateKeyAccess;
class ContainerApiKeysTestAccess;
using ContainerApiKeysReadKey =
    base::PassKey<ContainerCreateKeyAccess, ContainerApiKeysTestAccess>;

// The string values of magician.toml's [api_keys] table. Every value in the
// table must be a single-line basic or literal string; anything else, a
// dotted, array or inline api_keys, or a document this reader cannot follow,
// is an error that names no value. Only openai_api_key and anthropic_api_key
// are kept, as ApiKeysConfig (config.rs:333-339) keeps them; other keys are
// checked and dropped. No [api_keys] table is no keys. Nothing outside the
// table is kept.
base::expected<ContainerApiKeys, std::string> ReadContainerApiKeys(
    ContainerApiKeysReadKey,
    std::string_view toml);

class ContainerApiKeys {
 public:
  ContainerApiKeys();
  ContainerApiKeys(ContainerApiKeys&&);
  ContainerApiKeys& operator=(ContainerApiKeys&&);
  ContainerApiKeys(const ContainerApiKeys&) = delete;
  ContainerApiKeys& operator=(const ContainerApiKeys&) = delete;
  ~ContainerApiKeys();

  // No key is set. An empty value is not set (`!is_empty()`,
  // container/mod.rs:129,135).
  bool empty() const;

  // The environment names of the keys that are set, in the env-file's order.
  std::vector<std::string_view> Names() const;

  // The env-file both container CLIs read with --env-file: one
  // `NAME=VALUE\n` line per set key, the value as is. docker's kvfile and
  // Apple Container's port of it (Parser.envFile) keep everything after the
  // first `=` of a line. A value that would not survive that, because it has
  // a line break (\n, \r, \v, \f, U+0085, U+2028, U+2029) or NUL, is not
  // UTF-8, or is over kMaxContainerApiKeyBytes, is an error naming the key
  // only. Tauri put the same values on argv (docker.rs:279-282,
  // apple.rs:310-313).
  base::expected<std::string, std::string> EnvFileContents() const;

  // `text` with every occurrence of a set value replaced by kRedactedValue,
  // for a CLI error line the create path reports. Every byte any value
  // covers is found on the original text first, and each run of covered
  // bytes becomes one kRedactedValue, so a value inside another, or one
  // overlapping another, never leaves a remainder of either. A value
  // shorter than kMinRedactableApiKeyBytes that occurs in `text` makes the
  // answer kRedactionWithheld.
  std::string Redact(std::string_view text) const;

 private:
  friend base::expected<ContainerApiKeys, std::string> ReadContainerApiKeys(
      ContainerApiKeysReadKey,
      std::string_view toml);

  std::string openai_api_key_;
  std::string anthropic_api_key_;
};

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_API_KEYS_H_
