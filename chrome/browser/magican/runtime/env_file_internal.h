// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_ENV_FILE_INTERNAL_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_ENV_FILE_INTERNAL_H_

#include <map>
#include <optional>
#include <string>
#include <string_view>

// The halves of the local env editor that answer raw values: the parser,
// the editor and the preview (self review r1 m3). A private header of
// :core: BUILD.gn's `public` list for :core leaves it out, and only
// :unit_tests is a friend, so :runtime (the service and the WebUI handler)
// cannot include it. :core's own callers reach these through env_file.h's
// ReadEnvSnapshot and SaveEnvValue, which answer only the masked snapshot.
namespace magican::runtime {

// parse_env_values (env_file.rs:255-263): `KEY=value` and `export
// KEY=value` lines; the last assignment of a key wins.
std::map<std::string, std::string> ParseEnvValues(std::string_view content);

// update_env_content (env_file.rs:265-298): the first assignment of `key`
// becomes `value` and later ones go; a new key is appended under Tauri's
// marker. A nullopt `value` removes every assignment of `key`. A value with
// a `$` and no `'` is single-quoted, so dotenvy does not expand it; Tauri
// double-quotes it. A save never passes a value with a `$` and a `'`, or
// one with a `$` that ends in an odd run of `\` (IsSavableEnvValue).
std::string UpdateEnvContent(std::string_view content,
                             std::string_view key,
                             std::optional<std::string_view> value);

// value_preview (env_file.rs:378-397): "Not set", "Empty", the value of a
// key that is not secret, else four bullets only. Tauri adds a secret's last
// four characters; the browser sends no part of a secret and not its length.
std::string ValuePreview(std::string_view value, bool secret, bool present);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_ENV_FILE_INTERNAL_H_
