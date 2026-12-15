// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_WORKSPACE_SIGN_IN_PATH_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_WORKSPACE_SIGN_IN_PATH_H_

#include <algorithm>
#include <optional>
#include <string_view>

#include "base/files/file_path.h"
#include "base/values.h"

namespace magican::startup {

// A browser-owned sign-in mapping nominates one exact profile directory.
// Reject aliases and non-component paths before looking up its attributes.
inline std::optional<base::FilePath> MappedSignInProfile(
    const base::DictValue& mappings,
    std::string_view key,
    const base::FilePath& profile_root) {
  const auto* directory = mappings.FindString(key);
  if (!directory || std::ranges::any_of(mappings, [&](const auto& entry) {
        return entry.first != key && entry.second.is_string() &&
               entry.second.GetString() == *directory;
      })) {
    return std::nullopt;
  }
  const auto name = base::FilePath::FromUTF8Unsafe(*directory);
  if (name.empty() || name != name.BaseName() || name.ReferencesParent() ||
      name == base::FilePath(FILE_PATH_LITERAL("."))) {
    return std::nullopt;
  }
  return profile_root.Append(name);
}

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_WORKSPACE_SIGN_IN_PATH_H_
