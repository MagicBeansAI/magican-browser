// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_PATHS_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_PATHS_H_

#include <array>
#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"

namespace magican::runtime {

// native_runtime.rs:19-20.
inline constexpr char kNativeRuntimeName[] = "Native services";
inline constexpr char kLaunchAgentLabel[] = "ai.magicbeans.magican.backend";

// What installed_by_desktop() needs under the prefix on Apple Silicon
// (native_runtime.rs:229-233,554-567).
inline constexpr std::array<std::string_view, 4> kInstalledPrefixFiles = {
    "MANIFEST.yaml", "magician.bin", "magicutor.bin", "magic-supervisor.bin"};

// $HOME when it is absolute, else the passwd entry. Never a temporary
// directory. Empty when neither is known.
base::FilePath HomeDirectory();

// install_prefix() (native_runtime.rs:71-77): MAGICIAN_PREFIX when set and
// non-empty, else <home>/.magician. Tauri accepts a relative prefix; the
// browser does not, and returns empty for it or for an empty home.
base::FilePath InstallPrefixFrom(const std::optional<std::string>& env_prefix,
                                 const base::FilePath& home);
base::FilePath InstallPrefix(const base::FilePath& home);

// <home>/Library/Application Support/dev.magician.desktop (manifest.rs:50).
base::FilePath SupportDirectory(const base::FilePath& home);

// <support>/install-manifest.json (manifest.rs:65).
base::FilePath InstallManifestPath(const base::FilePath& home);

// <home>/Library/LaunchAgents/<label>.plist (native_runtime.rs:1547-1555).
base::FilePath LaunchAgentPlistPath(const base::FilePath& home);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_PATHS_H_
