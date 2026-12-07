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

// Unicode scalar values, not bytes. Invalid UTF-8 is refused (nullopt),
// never repaired. Controls (C0, DEL, C1) are removed. A result longer than
// `max_scalars` is clipped to that many scalars: the browser bounds a
// moment before it is sent, and the engine refuses an over-cap body.
std::optional<std::string> CleanClip(std::string_view utf8, size_t max_scalars);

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
