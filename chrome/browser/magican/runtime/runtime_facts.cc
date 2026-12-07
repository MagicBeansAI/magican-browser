// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/runtime_facts.h"

#include <sys/stat.h>

#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/threading/scoped_blocking_call.h"
#include "build/build_config.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/settings/settings_store.h"

namespace magican::runtime {
namespace {

constexpr size_t kMaxManifestBytes = 1024 * 1024;

#if defined(ARCH_CPU_ARM64)
// Path::is_file(): follows symlinks, then a regular file.
bool IsRegularFile(const base::FilePath& path) {
  struct stat info = {};
  return stat(path.value().c_str(), &info) == 0 && S_ISREG(info.st_mode);
}
#endif

// installed_by_desktop() (native_runtime.rs:229-233).
bool InstalledByDesktop(const base::FilePath& home) {
  std::string manifest;
  if (!base::ReadFileToStringWithMaxSize(InstallManifestPath(home), &manifest,
                                         kMaxManifestBytes) ||
      !ManifestNamesNativeRuntime(manifest)) {
    return false;
  }
#if defined(ARCH_CPU_ARM64)
  const base::FilePath prefix = InstallPrefix(home);
  if (prefix.empty()) {
    return false;
  }
  for (std::string_view name : kInstalledPrefixFiles) {
    if (!IsRegularFile(prefix.AppendASCII(name))) {
      return false;
    }
  }
  return true;
#else
  // platform_target() refuses Intel Macs (native_runtime.rs:107-113).
  return false;
#endif
}

}  // namespace

RuntimeFacts::RuntimeFacts() = default;
RuntimeFacts::RuntimeFacts(const RuntimeFacts&) = default;
RuntimeFacts::RuntimeFacts(RuntimeFacts&&) = default;
RuntimeFacts& RuntimeFacts::operator=(const RuntimeFacts&) = default;
RuntimeFacts& RuntimeFacts::operator=(RuntimeFacts&&) = default;
RuntimeFacts::~RuntimeFacts() = default;

Placement RuntimeFacts::placement() const {
  return ChoosePlacement(installed_by_desktop, config, env_manage);
}

RuntimeFacts ReadRuntimeFacts() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  RuntimeFacts facts;
  facts.env_manage = ManageRuntimeFromEnv(
      base::Environment::Create()->GetVar("MAGICIAN_DESKTOP_MANAGE_RUNTIME"));
  facts.home = HomeDirectory();
  if (facts.home.empty()) {
    return facts;
  }
  const base::FilePath config_path =
      settings::ConfigPathForHome(facts.home, "macos");
  facts.config_file_exists = base::PathExists(config_path);
  // A missing file is an empty document, which is every default.
  const auto toml = settings::ReadConfigFile(config_path);
  if (toml.has_value()) {
    std::optional<RuntimeConfig> parsed = ParseRuntimeConfigStrictly(*toml);
    facts.config_loads = parsed.has_value();
    facts.updates = settings::ReadUpdatePreferences(*toml);
    // ParseRuntimeConfig's fallback to every default.
    facts.config = std::move(parsed).value_or(RuntimeConfig());
  }
  facts.installed_by_desktop = InstalledByDesktop(facts.home);
  return facts;
}

}  // namespace magican::runtime
