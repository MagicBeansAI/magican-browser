// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_HOST_PREREQUISITES_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_HOST_PREREQUISITES_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/runtime/setup_plan.h"
#include "chrome/browser/magican/runtime/tool_runner.h"

// Tauri's host bootstrap before setup (setup.rs:559-707): the reviewed
// programs a placement needs on this Mac, and their Homebrew installs.
namespace magican::runtime {

enum class PrerequisiteInstaller { kHomebrew, kHomebrewFormula };

// One host_prerequisites entry of magician-components' setup_catalog.yaml
// (:125-166 at ef2b2b765). Only the macOS ones: Linux has no browser.
struct HostPrerequisite {
  std::string_view id;
  std::string_view label;
  // Space-separated program names, all of which must exist.
  std::string_view bins;
  PrerequisiteInstaller install = PrerequisiteInstaller::kHomebrewFormula;
  std::string_view formula;
};

// host_prerequisite_profiles macos_container and macos_native
// (setup_catalog.yaml:168-171) in display order. Empty for the existing local
// and remote placements (setup.rs:563-574).
std::vector<HostPrerequisite> HostPrerequisitesFor(SetupPlacement placement);

// What the probes and the installs touch on this Mac.
class HostTools {
 public:
  virtual ~HostTools() = default;
  // Path::is_file(): follows symlinks, then a regular file.
  virtual bool IsFile(const base::FilePath& path) = 0;
  // A regular file with an execute bit.
  virtual bool IsExecutable(const base::FilePath& path) = 0;
  virtual std::optional<std::string> PathEnv() = 0;
  // `brew install <formula>`.
  virtual ToolResult InstallFormula(const base::FilePath& brew,
                                    std::string_view formula) = 0;
};

class SystemHostTools : public HostTools {
 public:
  SystemHostTools();
  ~SystemHostTools() override;

  bool IsFile(const base::FilePath& path) override;
  bool IsExecutable(const base::FilePath& path) override;
  std::optional<std::string> PathEnv() override;
  ToolResult InstallFormula(const base::FilePath& brew,
                            std::string_view formula) override;
};

// Tauri waits on `brew install` without a limit.
inline constexpr base::TimeDelta kFormulaInstallTimeout = base::Minutes(30);

// find_brew_path (container/mod.rs:240-252): the Apple Silicon or Intel
// Homebrew. Empty where Tauri falls back to a bare `brew` from PATH.
base::FilePath FindBrewPath(HostTools& tools);

// resolve_program (runtime-core process.rs:32-53) for a bare name: the first
// executable `name` in an absolute PATH entry. Empty when there is none.
base::FilePath FindProgramOnPath(HostTools& tools, std::string_view name);

// host_binary_exists (setup.rs:576-592).
bool HostBinaryExists(HostTools& tools, std::string_view binary);

// host_prerequisite_plan (setup.rs:603-619).
std::vector<HostPrerequisitePlanItem> HostPrerequisitePlan(
    HostTools& tools,
    SetupPlacement placement);

// The browser does not run Homebrew's network installer with an askpass
// helper (container/mod.rs:256-337). A missing Homebrew stops setup here.
inline constexpr char kHomebrewRequired[] =
    "Homebrew is required. Install it from https://brew.sh, then restart "
    "Magican setup.";

// install_host_prerequisites (setup.rs:621-707). `progress` is called for
// each install, at Tauri's InstallingPrerequisites progress. Blocking.
base::expected<void, std::string> InstallHostPrerequisites(
    HostTools& tools,
    SetupPlacement placement,
    base::FunctionRef<void(double progress, std::string_view message)>
        progress);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_HOST_PREREQUISITES_H_
