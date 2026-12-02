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
// KEY=value` entries; the last assignment of a key wins. Lines are grouped
// into entries as dotenvy 0.15.7, the backend's loader, groups them
// (QuotedLines, iter.rs:84-179), which Tauri does not: a line that begins
// inside a quote an earlier line left open is part of that entry's value,
// never a key, and an entry the file ends inside sets nothing.
std::map<std::string, std::string> ParseEnvValues(std::string_view content);

// update_env_content (env_file.rs:265-298), over ParseEnvValues' entries:
// the first entry of `key` becomes `value`, with all its lines, and later
// ones go; a new key is appended under Tauri's marker. A nullopt `value`
// removes every entry of `key`, an entry the file ends inside too. Every
// other entry keeps its lines byte for byte, as Tauri keeps lines: a CR
// before a line's LF goes, and the file ends in an LF. A value with a `$`
// and no `'` is single-quoted, so dotenvy does not expand it; Tauri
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
