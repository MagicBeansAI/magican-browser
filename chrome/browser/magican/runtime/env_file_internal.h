// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_ENV_FILE_INTERNAL_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_ENV_FILE_INTERNAL_H_

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/env_file.h"

// The halves of the local env editor that answer raw values: the parser,
// the editor and the preview (self review r1 m3). A private header of
// :core: BUILD.gn's `public` list for :core leaves it out, and only
// :unit_tests is a friend, so :runtime (the service and the WebUI handler)
// cannot include it. :core's own callers reach these through env_file.h's
// ReadEnvSnapshot and SaveEnvValue, which answer only the masked snapshot.
namespace magican::runtime {

// What the backend's loader makes of a file: dotenvy 0.15.7's
// from_filename, which runs Iter::load (iter.rs:29-40; magician-bin
// main.rs:5803-5834). It reads entries in order and stops at the first one
// it fails, so nothing at or after that entry is set.
struct EnvFileRead {
  EnvFileRead();
  EnvFileRead(const EnvFileRead&);
  EnvFileRead(EnvFileRead&&);
  EnvFileRead& operator=(const EnvFileRead&);
  EnvFileRead& operator=(EnvFileRead&&);
  ~EnvFileRead();

  // Each key dotenvy sets, with its value: the first assignment of the key
  // (iter.rs:34-36), among the entries before the first failed one.
  std::map<std::string, std::string> values;
  // The keys of `values` whose value has a substitution (`$NAME`,
  // `${NAME}`). Its text is left out of `values`: dotenvy takes it from the
  // backend's environment.
  std::set<std::string> expanded;
  // The keys assigned at or after the first failed entry (its own key too,
  // once its `=` is read) that are not in `values`: the backend skips them.
  std::set<std::string> skipped;
  // Whether an entry fails, so dotenvy stops there.
  bool stops = false;
};

// ParseEnvFile reads `content` as dotenvy does. Lines are grouped into
// entries by dotenvy's line reader (QuotedLines, iter.rs:84-179): a line
// that begins inside a quote an earlier line left open is part of that
// entry's value, never a key. Each entry is read by dotenvy's parse_line
// and parse_value (parse.rs:41-258): keys are [A-Za-z_][A-Za-z0-9_.]*,
// after an optional `export`; values follow dotenvy's quotes, escapes,
// comments and substitutions. An entry fails where dotenvy answers
// Err(LineParse): an entry the file ends inside, a line that is not a
// `KEY=value` assignment, comment or blank, or a value parse_value refuses
// (an unquoted space before more text, an unknown escape, a quote left
// open). A value with a NUL fails too: the backend's set_var panics on it.
EnvFileRead ParseEnvFile(std::string_view content);

// update_env_content (env_file.rs:265-298), over ParseEnvFile's entries:
// the first entry of `key` becomes `value`, with all its lines, and later
// ones go; a new key is appended under Tauri's marker. An entry is `key`'s
// when parse_line reads `key` and its `=`, whether or not its value parses.
// A nullopt `value` removes every entry of `key`. Of an entry of `key` the
// file ends inside (a quote left open), only the first line is replaced or
// removed: the lines its quote swallowed are kept and read again as
// entries, so a key among them survives, and one of `key` goes. Every other
// entry keeps its lines byte for byte, as Tauri keeps lines: a CR before a
// line's LF goes, and the file ends in an LF.
// A value with a `$` and no `'` is single-quoted, so dotenvy does not
// expand it; Tauri double-quotes it. A save never passes a value with a `$`
// and a `'`, or one with a `$` that ends in an odd run of `\`
// (IsSavableEnvValue).
std::string UpdateEnvContent(std::string_view content,
                             std::string_view key,
                             std::optional<std::string_view> value);

// SaveEnvValue, with `before_check` run after the new content is written to
// its temporary file and right before the file is read again for the
// compare-and-swap: a test changes the file there to stand in for Magican
// Desktop saving in between.
base::expected<base::DictValue, std::string> SaveEnvValueForTesting(
    const ActiveEnvFile& file,
    const EnvValueEdit& edit,
    base::FunctionRef<void()> before_check);

// value_preview (env_file.rs:378-397): "Not set", "Empty", the value of a
// key that is not secret, else four bullets only. Tauri adds a secret's last
// four characters; the browser sends no part of a secret and not its length.
std::string ValuePreview(std::string_view value, bool secret, bool present);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_ENV_FILE_INTERNAL_H_
