// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/host_prerequisites.h"

#include <sys/stat.h>

#include <algorithm>
#include <array>

#include "base/environment.h"
#include "base/strings/strcat.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"

namespace magican::runtime {
namespace {

constexpr HostPrerequisite kHomebrew = {"homebrew", "Homebrew", "brew",
                                        PrerequisiteInstaller::kHomebrew, ""};
constexpr HostPrerequisite kPython = {"python3", "Python 3", "python3",
                                      PrerequisiteInstaller::kHomebrewFormula,
                                      "python@3"};
constexpr HostPrerequisite kNode = {"node", "Node.js and npm", "node npm",
                                    PrerequisiteInstaller::kHomebrewFormula,
                                    "node"};
constexpr HostPrerequisite kUv = {"uv", "uv Python package manager", "uv",
                                  PrerequisiteInstaller::kHomebrewFormula,
                                  "uv"};
constexpr HostPrerequisite kRipgrep = {"ripgrep", "ripgrep", "rg",
                                       PrerequisiteInstaller::kHomebrewFormula,
                                       "ripgrep"};

constexpr std::array<std::string_view, 2> kBrewPaths = {
    "/opt/homebrew/bin/brew", "/usr/local/bin/brew"};
// host_binary_exists' fallbacks after PATH (setup.rs:587-591).
constexpr std::array<std::string_view, 2> kHomebrewBinDirs = {
    "/opt/homebrew/bin", "/usr/local/bin"};

std::vector<std::string_view> Bins(const HostPrerequisite& prerequisite) {
  return base::SplitStringPiece(prerequisite.bins, " ", base::TRIM_WHITESPACE,
                                base::SPLIT_WANT_NONEMPTY);
}

bool AllBinsExist(HostTools& tools, const HostPrerequisite& prerequisite) {
  return std::ranges::all_of(Bins(prerequisite), [&tools](std::string_view b) {
    return HostBinaryExists(tools, b);
  });
}

}  // namespace

std::vector<HostPrerequisite> HostPrerequisitesFor(SetupPlacement placement) {
  switch (placement) {
    case SetupPlacement::kManagedContainer:
      return {kHomebrew, kPython};
    case SetupPlacement::kNativeInstall:
      return {kHomebrew, kPython, kNode, kUv, kRipgrep};
    case SetupPlacement::kExistingLocal:
    case SetupPlacement::kRemote:
      return {};
  }
  return {};
}

SystemHostTools::SystemHostTools() = default;
SystemHostTools::~SystemHostTools() = default;

bool SystemHostTools::IsFile(const base::FilePath& path) {
  struct stat info = {};
  return stat(path.value().c_str(), &info) == 0 && S_ISREG(info.st_mode);
}

bool SystemHostTools::IsExecutable(const base::FilePath& path) {
  struct stat info = {};
  return stat(path.value().c_str(), &info) == 0 && S_ISREG(info.st_mode) &&
         (info.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0;
}

std::optional<std::string> SystemHostTools::PathEnv() {
  return base::Environment::Create()->GetVar("PATH");
}

ToolResult SystemHostTools::InstallFormula(const base::FilePath& brew,
                                           std::string_view formula) {
  ToolOptions options;
  // brew's downloads and builds go with it on a timeout.
  options.new_process_group = true;
  return RunToolWith(brew, {"install", std::string(formula)},
                     kFormulaInstallTimeout, options);
}

base::FilePath FindBrewPath(HostTools& tools) {
  for (std::string_view path : kBrewPaths) {
    if (tools.IsFile(base::FilePath(path))) {
      return base::FilePath(path);
    }
  }
  return base::FilePath();
}

base::FilePath FindProgramOnPath(HostTools& tools, std::string_view name) {
  const std::optional<std::string> path = tools.PathEnv();
  if (!path || name.empty() || name.find('/') != std::string_view::npos) {
    return base::FilePath();
  }
  for (std::string_view dir : base::SplitStringPiece(
           *path, ":", base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    const base::FilePath directory(dir);
    if (!directory.IsAbsolute()) {
      continue;
    }
    const base::FilePath candidate = directory.Append(name);
    if (tools.IsExecutable(candidate)) {
      return candidate;
    }
  }
  return base::FilePath();
}

bool HostBinaryExists(HostTools& tools, std::string_view binary) {
  if (binary == "brew") {
    return !FindBrewPath(tools).empty();
  }
  if (!FindProgramOnPath(tools, binary).empty()) {
    return true;
  }
  return std::ranges::any_of(kHomebrewBinDirs, [&](std::string_view dir) {
    return tools.IsFile(base::FilePath(dir).Append(binary));
  });
}

std::vector<HostPrerequisitePlanItem> HostPrerequisitePlan(
    HostTools& tools,
    SetupPlacement placement) {
  std::vector<HostPrerequisitePlanItem> plan;
  for (const HostPrerequisite& prerequisite : HostPrerequisitesFor(placement)) {
    plan.push_back({std::string(prerequisite.id),
                    std::string(prerequisite.label),
                    AllBinsExist(tools, prerequisite)});
  }
  return plan;
}

base::expected<void, std::string> InstallHostPrerequisites(
    HostTools& tools,
    SetupPlacement placement,
    base::FunctionRef<void(double progress, std::string_view message)>
        progress) {
  const std::vector<HostPrerequisite> prerequisites =
      HostPrerequisitesFor(placement);
  if (std::ranges::all_of(prerequisites, [&tools](const auto& prerequisite) {
        return AllBinsExist(tools, prerequisite);
      })) {
    return base::ok();
  }
  const double count =
      static_cast<double>(std::max<size_t>(prerequisites.size(), 1));
  for (size_t index = 0; index < prerequisites.size(); ++index) {
    const HostPrerequisite& prerequisite = prerequisites[index];
    if (AllBinsExist(tools, prerequisite)) {
      continue;
    }
    progress(0.06 + (static_cast<double>(index) / count) * 0.08,
             base::StrCat({"Installing ", prerequisite.label, "…"}));
    switch (prerequisite.install) {
      case PrerequisiteInstaller::kHomebrew:
        return base::unexpected(kHomebrewRequired);
      case PrerequisiteInstaller::kHomebrewFormula: {
        const base::FilePath brew = FindBrewPath(tools);
        if (brew.empty()) {
          return base::unexpected(
              base::StrCat({prerequisite.label,
                            " requires Homebrew, but Homebrew setup did not "
                            "complete"}));
        }
        const ToolResult result =
            tools.InstallFormula(brew, prerequisite.formula);
        if (!result.success()) {
          std::string_view detail = FirstLine(result.err);
          if (result.timed_out) {
            detail = "brew timed out after 30 minutes";
          } else if (!result.launched) {
            detail = "brew could not be started";
          }
          return base::unexpected(base::StrCat(
              {"Could not install ", prerequisite.label, ": ", detail}));
        }
        break;
      }
    }
    std::vector<std::string_view> missing;
    for (std::string_view bin : Bins(prerequisite)) {
      if (!HostBinaryExists(tools, bin)) {
        missing.push_back(bin);
      }
    }
    if (!missing.empty()) {
      return base::unexpected(
          base::StrCat({prerequisite.label,
                        " installation completed, but these programs are still "
                        "unavailable: ",
                        base::JoinString(missing, ", ")}));
    }
  }
  return base::ok();
}

}  // namespace magican::runtime
