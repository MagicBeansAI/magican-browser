// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_COMMON_PRIVATE_RUN_DIR_H_
#define CHROME_BROWSER_MAGICAN_COMMON_PRIVATE_RUN_DIR_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/types/expected.h"

namespace magican {

enum class RunDirError { kMissing, kInvalid, kUnavailable };
enum class RunDirMode { kExisting, kCreate };

base::expected<std::optional<std::string>, RunDirError>
ParsePrivateRunDirectoryBootstrap(std::string_view document);

// xdg_base, when provided, has already passed the private directory checks.
base::expected<base::FilePath, RunDirError> ResolvePrivateRunDirectory(
    bool is_mac,
    const base::FilePath& home,
    std::optional<std::string_view> environment,
    std::optional<std::string_view> configured,
    const base::FilePath& xdg_base);

base::expected<base::FilePath, RunDirError> GetPrivateRunDirectory();

base::expected<base::ScopedFD, RunDirError> OpenPrivateRunDirectory(
    const base::FilePath& path,
    RunDirMode mode = RunDirMode::kExisting);

base::expected<base::FilePath, RunDirError> PrivateRunSocketPath(
    const base::FilePath& directory,
    std::string_view relative_name);

// Leaves stored outside the notes volume retain the selected root's binding.
// Returns empty for a root that cannot be resolved to an existing directory.
std::string ScopedRuntimeOwnerMarker(const base::FilePath& root,
                                     std::string_view leaf);

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_COMMON_PRIVATE_RUN_DIR_H_
