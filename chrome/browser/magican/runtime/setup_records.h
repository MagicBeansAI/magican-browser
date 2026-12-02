// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_RECORDS_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_RECORDS_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/host_prerequisites.h"

// What setup records on disk: the install manifest (manifest.rs) and, of
// onboarding.json, only the completion fields (C1 Q5).
namespace magican::runtime {

// PreExistingState (manifest.rs:37-47). The defaults are the conservative
// "assume pre-existing" setup uses when no snapshot was taken
// (setup.rs:949-954).
struct PreExistingState {
  bool homebrew = true;
  bool container_runtime = true;
  bool native_backend = true;
  bool native_service = true;
};

// snapshot_pre_existing (manifest.rs:69-120). `version_ok` runs
// `<program> --version` and answers whether it succeeded. Blocking.
PreExistingState SnapshotPreExisting(
    HostTools& tools,
    const base::FilePath& prefix,
    const base::FilePath& launch_agent_plist,
    base::FunctionRef<bool(const base::FilePath& program)> version_ok);

// InstalledArtifacts and InstallManifest (manifest.rs:5-35).
struct InstalledArtifacts {
  bool homebrew = false;
  std::string container_runtime;
  std::string container_image;
  std::string container_name;
  bool launch_agent = false;
  std::string native_prefix;
  std::string native_service;
  std::string native_package_version;
};
struct InstallManifest {
  std::string installed_at;
  std::string platform;
  std::string runtime;
  InstalledArtifacts installed_by_us;
  PreExistingState pre_existing;
  std::vector<std::string> data_dirs;
};
base::DictValue InstallManifestValue(const InstallManifest& manifest);

// read_manifest (manifest.rs:146-165) of install-manifest.json's text, for
// uninstall (P2-02 slice 5). A missing required field, or any field of the
// wrong type, is nullopt, as serde then fails the whole file; unknown fields
// are ignored. A missing installed_by_us field is false or "", serde's
// default. A missing pre_existing field is true, where serde's default is
// false, so uninstall leaves that piece in place: the conservative reading
// of a manifest Tauri did not write (Tauri always writes every field).
std::optional<InstallManifest> ParseInstallManifest(std::string_view json);

// The native install's manifest (setup.rs:943-973).
InstallManifest NativeInstallManifest(std::string installed_at,
                                      const base::FilePath& prefix,
                                      std::string package_version,
                                      const PreExistingState& pre_existing,
                                      const base::FilePath& runtime_root);

// The managed container's manifest (setup.rs:1210-1252): the runtime by
// name, Homebrew as installed by setup when it was missing before and
// `homebrew_available` now, and the runtime as "none" when it was there
// before, else "apple-container" or "colima+docker". launch_agent stays
// false: the browser never applies launch_at_login (C1 Q3), where Tauri
// records the config's value.
InstallManifest ContainerInstallManifest(std::string installed_at,
                                         std::string_view runtime_name,
                                         std::string image,
                                         std::string name,
                                         const PreExistingState& pre_existing,
                                         bool homebrew_available,
                                         const base::FilePath& data_dir);

// timestamp_iso8601 (setup.rs:1365-1380): `date -u +%Y-%m-%dT%H:%M:%SZ`.
std::string Iso8601(base::Time time);

// platform_string (manifest.rs:122-125): "macos-aarch64" or "macos-x86_64".
std::string PlatformString();

// write_manifest (manifest.rs:127-144): pretty JSON to
// install-manifest.json.tmp, then renamed into place. Blocking.
base::expected<void, std::string> WriteInstallManifest(
    const base::FilePath& path,
    const InstallManifest& manifest);

// <support>/config/onboarding.json (onboarding.rs:530-534).
base::FilePath OnboardingStatePath(const base::FilePath& support_dir);

// normalized_engine_origin (onboarding.rs:582-593).
base::expected<std::string, std::string> NormalizedEngineOrigin(
    std::string_view engine_url);

// mark_incomplete_for_engine (onboarding.rs:595-606) on the file's text,
// empty for a missing file: a new origin clears configured_setups; the
// origin is recorded, the workspace scope cleared, completed false and
// setup_started true. Every other field is kept as it is.
base::expected<std::string, std::string> MarkIncompleteForEngine(
    std::string_view current_json,
    std::string_view origin);

// The same on the file under `support_dir` as it is now: its new text, or
// the refusal MarkOnboardingIncomplete would give before writing. Nothing
// is written, so setup can check the file before anything changes, and
// write it later. Blocking.
base::expected<std::string, std::string> OnboardingMarkedIncomplete(
    const base::FilePath& support_dir,
    std::string_view engine_url);

// `json` as the onboarding state under `support_dir`, written atomically.
// Blocking.
base::expected<void, std::string> WriteOnboardingState(
    const base::FilePath& support_dir,
    std::string_view json);

// OnboardingMarkedIncomplete, then WriteOnboardingState. Blocking.
base::expected<void, std::string> MarkOnboardingIncomplete(
    const base::FilePath& support_dir,
    std::string_view engine_url);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_RECORDS_H_
