// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/setup_records.h"

#include <optional>
#include <utility>

#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/threading/scoped_blocking_call.h"
#include "build/build_config.h"
#include "chrome/browser/magican/runtime/native_package.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::runtime {
namespace {

// onboarding.rs:24.
constexpr int kOnboardingSchemaVersion = 1;
constexpr size_t kMaxOnboardingBytes = 1024 * 1024;

std::optional<std::string> PrettyJson(const base::DictValue& value) {
  return base::WriteJsonWithOptions(value,
                                    base::JSONWriter::OPTIONS_PRETTY_PRINT);
}

}  // namespace

PreExistingState SnapshotPreExisting(
    HostTools& tools,
    const base::FilePath& prefix,
    const base::FilePath& launch_agent_plist,
    base::FunctionRef<bool(const base::FilePath& program)> version_ok) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  PreExistingState state;
  // is_homebrew_available (container/mod.rs:230-238).
  base::FilePath brew = FindBrewPath(tools);
  if (brew.empty()) {
    brew = FindProgramOnPath(tools, "brew");
  }
  state.homebrew = !brew.empty() && version_ok(brew);
  // check_container_runtime_available (manifest.rs:87-120): Docker, then
  // Apple's container CLI, from PATH.
  state.container_runtime = false;
  for (std::string_view name : {"docker", "container"}) {
    const base::FilePath program = FindProgramOnPath(tools, name);
    if (!program.empty() && version_ok(program)) {
      state.container_runtime = true;
      break;
    }
  }
  state.native_backend = InstallPrefixPreExists(prefix);
  state.native_service =
      !launch_agent_plist.empty() && tools.IsFile(launch_agent_plist);
  return state;
}

base::DictValue InstallManifestValue(const InstallManifest& manifest) {
  const InstalledArtifacts& installed = manifest.installed_by_us;
  const PreExistingState& pre = manifest.pre_existing;
  base::ListValue data_dirs;
  for (const std::string& dir : manifest.data_dirs) {
    data_dirs.Append(dir);
  }
  base::DictValue value;
  value.Set("installed_at", manifest.installed_at);
  value.Set("platform", manifest.platform);
  value.Set("runtime", manifest.runtime);
  value.Set(
      "installed_by_us",
      base::DictValue()
          .Set("homebrew", installed.homebrew)
          .Set("container_runtime", installed.container_runtime)
          .Set("container_image", installed.container_image)
          .Set("container_name", installed.container_name)
          .Set("launch_agent", installed.launch_agent)
          .Set("native_prefix", installed.native_prefix)
          .Set("native_service", installed.native_service)
          .Set("native_package_version", installed.native_package_version));
  value.Set("pre_existing", base::DictValue()
                                .Set("homebrew", pre.homebrew)
                                .Set("container_runtime", pre.container_runtime)
                                .Set("native_backend", pre.native_backend)
                                .Set("native_service", pre.native_service));
  value.Set("data_dirs", std::move(data_dirs));
  return value;
}

std::optional<InstallManifest> ParseInstallManifest(std::string_view json) {
  const std::optional<base::DictValue> root =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!root) {
    return std::nullopt;
  }
  const std::string* installed_at = root->FindString("installed_at");
  const std::string* platform = root->FindString("platform");
  const std::string* runtime = root->FindString("runtime");
  const base::DictValue* installed = root->FindDict("installed_by_us");
  const base::DictValue* pre = root->FindDict("pre_existing");
  const base::ListValue* data_dirs = root->FindList("data_dirs");
  if (!installed_at || !platform || !runtime || !installed || !pre ||
      !data_dirs) {
    return std::nullopt;
  }
  InstallManifest manifest;
  manifest.installed_at = *installed_at;
  manifest.platform = *platform;
  manifest.runtime = *runtime;
  for (const base::Value& dir : *data_dirs) {
    if (!dir.is_string()) {
      return std::nullopt;
    }
    manifest.data_dirs.push_back(dir.GetString());
  }
  // A present field of the wrong type fails the file; a missing one keeps
  // the default already in `out`.
  const auto read_bool = [](const base::DictValue& dict, std::string_view key,
                            bool& out) {
    const base::Value* value = dict.Find(key);
    if (!value) {
      return true;
    }
    if (!value->is_bool()) {
      return false;
    }
    out = value->GetBool();
    return true;
  };
  const auto read_string = [](const base::DictValue& dict, std::string_view key,
                              std::string& out) {
    const base::Value* value = dict.Find(key);
    if (!value) {
      return true;
    }
    if (!value->is_string()) {
      return false;
    }
    out = value->GetString();
    return true;
  };
  InstalledArtifacts& artifacts = manifest.installed_by_us;
  PreExistingState& before = manifest.pre_existing;
  if (!read_bool(*installed, "homebrew", artifacts.homebrew) ||
      !read_string(*installed, "container_runtime",
                   artifacts.container_runtime) ||
      !read_string(*installed, "container_image", artifacts.container_image) ||
      !read_string(*installed, "container_name", artifacts.container_name) ||
      !read_bool(*installed, "launch_agent", artifacts.launch_agent) ||
      !read_string(*installed, "native_prefix", artifacts.native_prefix) ||
      !read_string(*installed, "native_service", artifacts.native_service) ||
      !read_string(*installed, "native_package_version",
                   artifacts.native_package_version) ||
      !read_bool(*pre, "homebrew", before.homebrew) ||
      !read_bool(*pre, "container_runtime", before.container_runtime) ||
      !read_bool(*pre, "native_backend", before.native_backend) ||
      !read_bool(*pre, "native_service", before.native_service)) {
    return std::nullopt;
  }
  return manifest;
}

InstallManifest NativeInstallManifest(std::string installed_at,
                                      const base::FilePath& prefix,
                                      std::string package_version,
                                      const PreExistingState& pre_existing,
                                      const base::FilePath& runtime_root) {
  InstallManifest manifest;
  manifest.installed_at = std::move(installed_at);
  manifest.platform = PlatformString();
  manifest.runtime = kNativeRuntimeName;
  manifest.installed_by_us.native_prefix = prefix.value();
  manifest.installed_by_us.native_service = kLaunchAgentLabel;
  manifest.installed_by_us.native_package_version = std::move(package_version);
  manifest.pre_existing = pre_existing;
  manifest.data_dirs = {runtime_root.value()};
  return manifest;
}

InstallManifest ContainerInstallManifest(std::string installed_at,
                                         std::string_view runtime_name,
                                         std::string image,
                                         std::string name,
                                         const PreExistingState& pre_existing,
                                         bool homebrew_available,
                                         const base::FilePath& data_dir) {
  InstallManifest manifest;
  manifest.installed_at = std::move(installed_at);
  manifest.platform = PlatformString();
  manifest.runtime = std::string(runtime_name);
  manifest.installed_by_us.homebrew =
      !pre_existing.homebrew && homebrew_available;
  if (pre_existing.container_runtime) {
    manifest.installed_by_us.container_runtime = "none";
  } else if (runtime_name == "Apple Container") {
    manifest.installed_by_us.container_runtime = "apple-container";
  } else if (runtime_name == "Docker") {
    manifest.installed_by_us.container_runtime = "colima+docker";
  } else {
    manifest.installed_by_us.container_runtime =
        base::ToLowerASCII(runtime_name);
  }
  manifest.installed_by_us.container_image = std::move(image);
  manifest.installed_by_us.container_name = std::move(name);
  manifest.pre_existing = pre_existing;
  manifest.data_dirs = {data_dir.value()};
  return manifest;
}

std::string Iso8601(base::Time time) {
  base::Time::Exploded exploded;
  time.UTCExplode(&exploded);
  return base::StringPrintf("%04d-%02d-%02dT%02d:%02d:%02dZ", exploded.year,
                            exploded.month, exploded.day_of_month,
                            exploded.hour, exploded.minute, exploded.second);
}

std::string PlatformString() {
#if defined(ARCH_CPU_ARM64)
  return "macos-aarch64";
#else
  return "macos-x86_64";
#endif
}

base::expected<void, std::string> WriteInstallManifest(
    const base::FilePath& path,
    const InstallManifest& manifest) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (!base::CreateDirectory(path.DirName())) {
    return base::unexpected("failed to create manifest directory");
  }
  const std::optional<std::string> json =
      PrettyJson(InstallManifestValue(manifest));
  if (!json) {
    return base::unexpected("failed to serialize manifest");
  }
  const base::FilePath temporary(path.value() + ".tmp");
  if (!base::WriteFile(temporary, *json)) {
    return base::unexpected("failed to write temporary manifest");
  }
  if (!base::ReplaceFile(temporary, path, nullptr)) {
    return base::unexpected("failed to rename manifest into place");
  }
  return base::ok();
}

base::FilePath OnboardingStatePath(const base::FilePath& support_dir) {
  return support_dir.empty()
             ? base::FilePath()
             : support_dir.Append("config").Append("onboarding.json");
}

base::expected<std::string, std::string> NormalizedEngineOrigin(
    std::string_view engine_url) {
  const GURL url(engine_url);
  if (!url.is_valid()) {
    return base::unexpected("The selected Magican server address is invalid");
  }
  if (!url.SchemeIsHTTPOrHTTPS() || !url.has_host() || url.has_username() ||
      url.has_password()) {
    return base::unexpected(
        "The selected Magican server must be an HTTP(S) origin");
  }
  return base::ok(url::Origin::Create(url).Serialize());
}

base::expected<std::string, std::string> MarkIncompleteForEngine(
    std::string_view current_json,
    std::string_view origin) {
  base::DictValue state;
  if (current_json.empty()) {
    state.Set("schema_version", kOnboardingSchemaVersion);
  } else {
    std::optional<base::DictValue> parsed =
        base::JSONReader::ReadDict(current_json, base::JSON_PARSE_RFC);
    if (!parsed) {
      return base::unexpected("Failed to parse onboarding choices");
    }
    state = std::move(*parsed);
    // `#[serde(default = "state_schema_version")]`: absent is current.
    if (const base::Value* version = state.Find("schema_version")) {
      if (!version->is_int()) {
        return base::unexpected("Failed to parse onboarding choices");
      }
      if (version->GetInt() != kOnboardingSchemaVersion) {
        return base::unexpected(
            base::StrCat({"Unsupported onboarding state version ",
                          base::NumberToString(version->GetInt())}));
      }
    }
  }
  const std::string* recorded = state.FindString("engine_origin");
  if (!recorded || *recorded != origin) {
    state.Set("configured_setups", base::ListValue());
  }
  state.Set("engine_origin", origin);
  state.Set("workspace_scope", base::Value());
  state.Set("completed", false);
  state.Set("setup_started", true);
  std::optional<std::string> json = PrettyJson(state);
  if (!json) {
    return base::unexpected("Failed to serialize onboarding choices");
  }
  return base::ok(std::move(*json));
}

base::expected<std::string, std::string> OnboardingMarkedIncomplete(
    const base::FilePath& support_dir,
    std::string_view engine_url) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  base::expected<std::string, std::string> origin =
      NormalizedEngineOrigin(engine_url);
  if (!origin.has_value()) {
    return base::unexpected(std::move(origin.error()));
  }
  const base::FilePath path = OnboardingStatePath(support_dir);
  if (path.empty()) {
    return base::unexpected("Onboarding state path has no parent");
  }
  std::string current;
  if (base::PathExists(path) &&
      !base::ReadFileToStringWithMaxSize(path, &current, kMaxOnboardingBytes)) {
    return base::unexpected(
        base::StrCat({"Failed to read onboarding choices at ", path.value()}));
  }
  return MarkIncompleteForEngine(current, *origin);
}

base::expected<void, std::string> WriteOnboardingState(
    const base::FilePath& support_dir,
    std::string_view json) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::FilePath path = OnboardingStatePath(support_dir);
  if (path.empty()) {
    return base::unexpected("Onboarding state path has no parent");
  }
  if (!base::CreateDirectory(path.DirName())) {
    return base::unexpected(
        base::StrCat({"Failed to create ", path.DirName().value()}));
  }
  if (!base::ImportantFileWriter::WriteFileAtomically(path, json)) {
    return base::unexpected("Failed to replace onboarding checkpoint");
  }
  return base::ok();
}

base::expected<void, std::string> MarkOnboardingIncomplete(
    const base::FilePath& support_dir,
    std::string_view engine_url) {
  base::expected<std::string, std::string> next =
      OnboardingMarkedIncomplete(support_dir, engine_url);
  if (!next.has_value()) {
    return base::unexpected(std::move(next.error()));
  }
  return WriteOnboardingState(support_dir, *next);
}

}  // namespace magican::runtime
