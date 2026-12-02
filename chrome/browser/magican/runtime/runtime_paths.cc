// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/runtime_paths.h"

#include <pwd.h>
#include <unistd.h>

#include <array>
#include <memory>

#include "base/environment.h"
#include "base/strings/strcat.h"

namespace magican::runtime {

base::FilePath HomeDirectory() {
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  if (const auto value = env->GetVar("HOME"); value && !value->empty()) {
    const base::FilePath home(*value);
    if (home.IsAbsolute()) {
      return home;
    }
  }
  // Unlike base::GetHomeDir(), this never falls back to a temporary directory.
  std::array<char, 16 * 1024> buffer;
  passwd record = {};
  passwd* result = nullptr;
  if (getpwuid_r(getuid(), &record, buffer.data(), buffer.size(), &result) !=
          0 ||
      !result || !record.pw_dir) {
    return {};
  }
  const base::FilePath home(record.pw_dir);
  return home.IsAbsolute() ? home : base::FilePath();
}

base::FilePath InstallPrefixFrom(const std::optional<std::string>& env_prefix,
                                 const base::FilePath& home) {
  if (env_prefix && !env_prefix->empty()) {
    const base::FilePath prefix(*env_prefix);
    return prefix.IsAbsolute() ? prefix : base::FilePath();
  }
  return home.empty() ? base::FilePath() : home.AppendASCII(".magician");
}

base::FilePath InstallPrefix(const base::FilePath& home) {
  return InstallPrefixFrom(
      base::Environment::Create()->GetVar("MAGICIAN_PREFIX"), home);
}

base::FilePath SupportDirectory(const base::FilePath& home) {
  return home.empty() ? base::FilePath()
                      : home.Append("Library")
                            .Append("Application Support")
                            .Append("dev.magician.desktop");
}

base::FilePath InstallManifestPath(const base::FilePath& home) {
  const base::FilePath support = SupportDirectory(home);
  return support.empty() ? support
                         : support.AppendASCII("install-manifest.json");
}

base::FilePath LaunchAgentPlistPath(const base::FilePath& home) {
  return home.empty()
             ? base::FilePath()
             : home.Append("Library")
                   .Append("LaunchAgents")
                   .AppendASCII(base::StrCat({kLaunchAgentLabel, ".plist"}));
}

std::vector<base::FilePath> UserDockerBinDirectories(
    const base::FilePath& home) {
  if (home.empty()) {
    return {};
  }
  return {home.Append(".docker").Append("bin"),
          home.Append(".orbstack").Append("bin"),
          home.Append(".rd").Append("bin")};
}

}  // namespace magican::runtime
