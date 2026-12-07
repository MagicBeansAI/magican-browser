// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_TEXT_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_TEXT_H_

#include <stddef.h>

#include <optional>
#include <string>
#include <string_view>

namespace magican::em {

// `kDrop` removes every control, including line breaks and tabs. Titles use
// it. `kSpace` maps tab, LF, CR, U+0085, U+2028 and U+2029 to one space,
// collapsing a run and trimming those spaces at the ends. Every other
// control is still removed. The mapping is applied before the scalar cap.
// Selection uses `kSpace`. This rollout does not clean or send an excerpt.
enum class CleanBreaks { kDrop, kSpace };

// Unicode scalar values, not bytes. Invalid UTF-8 is refused (nullopt),
// never repaired. A result longer than `max_scalars` is clipped to that
// many scalars: the browser bounds a moment before it is sent, and the
// engine refuses an over-cap body.
std::optional<std::string> CleanClip(
    std::string_view utf8,
    size_t max_scalars,
    CleanBreaks breaks = CleanBreaks::kDrop);

// Scalar count after the same validity check. nullopt when `utf8` is not
// valid UTF-8. Controls still count.
std::optional<size_t> ScalarCount(std::string_view utf8);

bool HasControlScalar(std::string_view utf8);

// 1–128 characters of [A-Za-z0-9_-].
bool IsOpaqueId(std::string_view id);

// `prefix` plus a fresh unguessable token. The result matches IsOpaqueId.
std::string NewOpaqueId(std::string_view prefix);

void Wipe(std::string* value);

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_TEXT_H_
