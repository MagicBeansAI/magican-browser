// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/uninstall_runner.h"

#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "base/apple/bundle_locations.h"
#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/memory/raw_ref.h"
#include "base/posix/safe_strerror.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/threading/scoped_blocking_call.h"
#include "chrome/browser/magican/runtime/container_create.h"
#include "chrome/browser/magican/runtime/native_service.h"
#include "chrome/browser/magican/runtime/runtime_facts.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/setup_plan.h"
#include "chrome/browser/magican/runtime/setup_records.h"

namespace magican::runtime {
namespace {

// Tauri's summary separator, U+2014 with a space on each side.
constexpr char kDash[] = " — ";
constexpr size_t kMaxManifestBytes = 1024 * 1024;
constexpr size_t kMaxPlistBytes = 1024 * 1024;
// SystemLaunchctlRunner's limit and timeout text (launch_agent_mac.cc).
constexpr base::TimeDelta kLaunchctlTimeout = base::Seconds(60);
constexpr char kLaunchctlTimedOut[] = "launchctl timed out after 60 seconds";

// launchctl in its own process group, otherwise SystemLaunchctlRunner.
class GroupedLaunchctlRunner : public LaunchctlRunner {
 public:
  GroupedLaunchctlRunner() = default;
  ~GroupedLaunchctlRunner() override = default;

  LaunchctlResult Run(const std::vector<std::string>& args) override {
    ToolOptions options;
    options.new_process_group = true;
    const ToolResult run = RunToolWith(base::FilePath(kLaunchctlPath), args,
                                       kLaunchctlTimeout, options);
    LaunchctlResult result;
    result.success = run.success();
    result.output = run.timed_out ? std::string(kLaunchctlTimedOut)
                                  : base::StrCat({run.err, "\n", run.out});
    return result;
  }
};

// The container CLI in its own process group, otherwise SystemContainerCli.
class GroupedContainerCli : public ContainerCli {
 public:
  GroupedContainerCli(ContainerTool tool, base::FilePath program)
      : tool_(tool), program_(std::move(program)) {}
  ~GroupedContainerCli() override = default;

  ContainerTool tool() const override { return tool_; }

  ToolResult Run(const std::vector<std::string>& args,
                 base::TimeDelta timeout) override {
    if (program_.empty()) {
      return ToolResult();
    }
    ToolOptions options;
    options.new_process_group = true;
    return RunToolWith(program_, args, timeout, options);
  }

 private:
  const ContainerTool tool_;
  const base::FilePath program_;
};

// Path::is_file(): follows symlinks, then a regular file.
bool IsFile(const base::FilePath& path) {
  struct stat info = {};
  return !path.empty() && stat(path.value().c_str(), &info) == 0 &&
         S_ISREG(info.st_mode);
}

// A name or image the CLI cannot read as an option. Tauri passes any; one
// that is empty or starts with '-' fails every command it is given.
bool IsCliOperand(std::string_view value) {
  return !value.empty() && !value.starts_with('-');
}

// The one line a failed child leaves in the summary.
std::string ChildFailure(const ToolResult& result, base::TimeDelta timeout) {
  if (!result.launched) {
    return "the program could not be started";
  }
  if (result.timed_out) {
    return base::StrCat({"timed out after ",
                         base::NumberToString(timeout.InSeconds()),
                         " seconds"});
  }
  return std::string(FirstLine(result.err));
}

std::string CountText(int count) {
  return base::StrCat({base::NumberToString(count),
                       count == 1 ? " protected item" : " protected items"});
}

// install-manifest.json, when it exists and parses (manifest.rs
// read_manifest()).
std::optional<InstallManifest> ReadManifest(const base::FilePath& path) {
  std::string text;
  if (path.empty() ||
      !base::ReadFileToStringWithMaxSize(path, &text, kMaxManifestBytes)) {
    return std::nullopt;
  }
  return ParseInstallManifest(text);
}

// What ProtectRegisteredRoot reads: the root the native service really uses.
struct RegisteredRoot {
  std::optional<base::FilePath> root;
  std::optional<base::FilePath> canonical;
};

// Read before the data goes (cleanup.rs:109-114): the root the native
// service really uses, re-seeded afterwards only when the run actually
// removed it. Its run/ is protected for every step (X1 r2 I5), so a
// recorded data folder that holds this root keeps it.
RegisteredRoot ProtectRegisteredRoot(const UninstallContext& context,
                                     UninstallRoots* roots) {
  RegisteredRoot registered;
  std::string plist;
  if (context.service_plist.empty() ||
      !base::ReadFileToStringWithMaxSize(context.service_plist, &plist,
                                         kMaxPlistBytes)) {
    return registered;
  }
  if (const auto ipc = PrivateRunDirFromPlist(plist)) {
    ProtectUninstallPath(*ipc, roots);
  }
  registered.root = RuntimeRootFromPlist(plist);
  if (registered.root) {
    ProtectRuntimeRoot(*registered.root, roots);
    const base::FilePath canonical =
        base::MakeAbsoluteFilePath(*registered.root);
    if (!canonical.empty()) {
      registered.canonical = canonical;
    }
  }
  return registered;
}

// Whether a recorded data folder is a symlink on a runtime root's route
// (C1, 2 Dec 15:30), so the whole run is refused before any step. Read with
// the roots every step uses. With no home, RemoveDataDirs deletes nothing,
// so nothing is refused.
bool AnyDataDirIsALinkOnARuntimeRoute(const InstallManifest& manifest,
                                      const UninstallRoots& roots) {
  if (roots.home.empty()) {
    return false;
  }
  for (const std::string& dir : manifest.data_dirs) {
    const base::expected<DeletionTarget, DeletionRefusal> target =
        ResolveDataDir(dir, roots);
    if (!target.has_value() &&
        target.error() == DeletionRefusal::kLinkOnRuntimeRoute) {
      return true;
    }
  }
  return false;
}

// The data folders kRemoveDataDirs deletes now (UninstallDataPaths), in
// manifest order: the target RemoveDataDirs deletes, by the path Delete
// sees. A refused one is left out, as nothing removes it. With no home
// nothing is deleted.
std::vector<std::string> DeletableDataPaths(
    const InstallManifest& manifest,
    const UninstallRoots& roots) {
  std::vector<std::string> paths;
  if (roots.home.empty()) {
    return paths;
  }
  for (const std::string& dir : manifest.data_dirs) {
    const base::expected<DeletionTarget, DeletionRefusal> target =
        ResolveDataDir(dir, roots);
    if (target.has_value()) {
      paths.push_back(target->path.value());
    }
  }
  return paths;
}

class Cleanup {
 public:
  Cleanup(const UninstallContext& context,
          UninstallHost& host,
          const InstallManifest& manifest)
      : context_(context),
        host_(host),
        manifest_(manifest),
        native_(manifest.runtime == kNativeRuntimeName),
        roots_(context.roots) {}

  // Read before the data goes (cleanup.rs:109-114): the root the native
  // service really uses, re-seeded afterwards only when this run actually
  // removed it. Its run/ is protected for every step (X1 r2 I5), so a
  // recorded data folder that holds this root keeps it.
  void ReadRegisteredRoot() {
    const RegisteredRoot registered =
        ProtectRegisteredRoot(*context_, &roots_);
    registered_root_ = registered.root;
    canonical_root_ = registered.canonical;
  }

  // Whether a recorded data folder is a symlink on a runtime root's route
  // (C1, 2 Dec 15:30), so the whole run is refused before any step. Read
  // after ReadRegisteredRoot, with the roots every step uses.
  bool RecordsALinkOnARuntimeRoute() const {
    return AnyDataDirIsALinkOnARuntimeRoute(*manifest_, roots_);
  }

  // The roots every step uses, with the registered root's run/ protected.
  const UninstallRoots& roots() const { return roots_; }

  // The data folders the user reviewed (RunUninstall). kRemoveDataDirs
  // deletes only these, whatever ResolveDataDir answers once it runs: a
  // recorded folder that appears, or resolves differently, after the review
  // is left in place, as one the review refused was never approved.
  void ApproveDataPaths(std::vector<std::string> paths) {
    approved_paths_ = std::move(paths);
  }

  void Run(UninstallStep step) {
    switch (step) {
      case UninstallStep::kStopRemoveContainer:
        StopAndRemoveContainer();
        return;
      case UninstallStep::kRemoveImage:
        RemoveContainerImage();
        return;
      case UninstallStep::kRemoveLaunchAgent:
        RemoveLaunchAgent();
        return;
      case UninstallStep::kRemoveInstalledTools:
        RemoveInstalledTools();
        return;
      case UninstallStep::kRemoveQuitMarker:
        RemoveQuitMarker();
        return;
      case UninstallStep::kStopNativeService:
        if (LaunchAgentResult stopped =
                StopService(host_->Launchctl(), context_->uid);
            stopped.has_value()) {
          Add("Stopped the native backend before removing its data.");
        } else {
          Add(
              base::StrCat({"Warning: could not stop the native backend "
                            "before removing its data",
                            kDash, stopped.error()}));
        }
        return;
      case UninstallStep::kWarnForeignNativeService:
        Add("Warning: the native backend service existed before Desktop "
            "setup and was left running; its data was removed under it.");
        return;
      case UninstallStep::kRemoveDataDirs:
        removed_ = RemoveDataDirs();
        return;
      case UninstallStep::kReseedAndStartNative:
        ReseedAndStartNative();
        return;
      case UninstallStep::kRemoveManifest:
        RemoveManifest();
        return;
    }
  }

  std::string Summary() {
    if (summary_.empty()) {
      summary_.push_back("Nothing to clean up.");
    }
    return base::JoinString(summary_, "\n");
  }

 private:
  void Add(std::string line) { summary_.push_back(std::move(line)); }

  // stop_and_remove_container (cleanup.rs:196-238): errors are ignored, as
  // the container may already be stopped or gone.
  void StopAndRemoveContainer() {
    if (native_) {
      return;
    }
    ContainerCli* const cli = host_->ContainerRuntime();
    if (!cli) {
      Add(base::StrCat({"No container runtime available", kDash,
                        "skipping container removal."}));
      return;
    }
    const std::string& name = manifest_->installed_by_us.container_name;
    if (!IsCliOperand(name)) {
      return;
    }
    if (cli->Run(StopArgs(name), kContainerCommandTimeout).success()) {
      Add(base::StrCat({"Stopped container \"", name, "\"."}));
    }
    if (cli->Run({"rm", name}, kContainerCommandTimeout).success()) {
      Add(base::StrCat({"Removed container \"", name, "\"."}));
    }
  }

  // remove_container_image (cleanup.rs:240-288): `docker rmi`, then
  // `container image remove`.
  void RemoveContainerImage() {
    const std::string& image = manifest_->installed_by_us.container_image;
    if (image.empty()) {
      return;
    }
    const std::string removed =
        base::StrCat({"Removed container image \"", image, "\"."});
    const std::string warning = base::StrCat(
        {"Warning: could not remove image \"", image, "\"", kDash});
    if (!IsCliOperand(image)) {
      Add(base::StrCat({warning, "the image name is not valid"}));
      return;
    }
    if (host_
            ->Run(host_->ToolProgram(ContainerTool::kDocker), {"rmi", image},
                  kContainerCommandTimeout)
            .success()) {
      Add(removed);
      return;
    }
    const ToolResult apple =
        host_->Run(host_->ToolProgram(ContainerTool::kAppleContainer),
                   {"image", "remove", image}, kContainerCommandTimeout);
    if (apple.success()) {
      Add(removed);
      return;
    }
    Add(base::StrCat({warning, ChildFailure(apple, kContainerCommandTimeout)}));
  }

  // remove_launch_agent (cleanup.rs:368-400): the legacy autostart agent,
  // only when the manifest says Desktop installed it.
  void RemoveLaunchAgent() {
    const base::FilePath& plist = context_->legacy_plist;
    if (!manifest_->installed_by_us.launch_agent || plist.empty() ||
        !base::PathExists(plist)) {
      return;
    }
    const base::expected<DeletionTarget, DeletionRefusal> target =
        ResolveFile(plist, roots_);
    if (!target.has_value() &&
        target.error() != DeletionRefusal::kNothingThere) {
      Add(base::StrCat({"REFUSED to remove the launch agent ", plist.value(),
                        " ", DeletionRefusalReason(target.error()), "."}));
      return;
    }
    // Unload first; it may already be unloaded.
    host_->Launchctl().Run({"unload", plist.value()});
    const DeletionResult deleted =
        target.has_value() ? Delete(*target, roots_) : DeletionResult();
    if (deleted.ok) {
      Add("Removed macOS launch agent.");
      return;
    }
    Add(base::StrCat(
        {"Warning: could not remove launch agent", kDash,
         deleted.error.empty() ? base::safe_strerror(ENOENT) : deleted.error}));
  }

  // unregister_service (native_runtime.rs:1468-1523) on macOS.
  base::expected<void, std::string> UnregisterService() {
    std::ignore = StopService(host_->Launchctl(), context_->uid);
    const base::FilePath& plist = context_->service_plist;
    if (plist.empty()) {
      return base::unexpected(
          std::string("Could not locate the home directory for LaunchAgents"));
    }
    const base::expected<DeletionTarget, DeletionRefusal> target =
        ResolveFile(plist, roots_);
    if (target.has_value()) {
      const DeletionResult deleted = Delete(*target, roots_);
      if (!deleted.ok && !deleted.not_found) {
        return base::unexpected(base::StrCat(
            {"Could not remove ", plist.value(), ": ", deleted.error}));
      }
    } else if (target.error() != DeletionRefusal::kNothingThere) {
      return base::unexpected(
          base::StrCat({"REFUSED to remove ", plist.value(), " ",
                        DeletionRefusalReason(target.error())}));
    }
    // stop_service left a `launchctl disable` override; clear it so a later
    // install is not silently disabled.
    host_->Launchctl().Run(EnableArgs(context_->uid));
    return base::ok();
  }

  // remove_installed_tools (cleanup.rs:402-537) on macOS.
  void RemoveInstalledTools() {
    const PreExistingState& before = manifest_->pre_existing;
    const InstalledArtifacts& ours = manifest_->installed_by_us;
    if (native_) {
      if (before.native_service) {
        Add(
            base::StrCat({"Native backend startup service existed before "
                          "Desktop setup",
                          kDash, "left in place."}));
      } else if (base::expected<void, std::string> unregistered =
                     UnregisterService();
                 unregistered.has_value()) {
        Add("Removed the native backend startup service.");
      } else {
        Add(
            base::StrCat({"Warning: could not remove the native backend "
                          "startup service",
                          kDash, unregistered.error()}));
      }
      if (before.native_backend) {
        Add(base::StrCat({"Native backend files existed before Desktop setup",
                          kDash, "left in place."}));
        return;
      }
      RemoveNativePrefix(base::FilePath(ours.native_prefix));
      return;
    }

    // Only the container runtime setup installed itself.
    if (before.container_runtime) {
      Add(base::StrCat(
          {"Container runtime was pre-existing", kDash, "left in place."}));
    } else if (ours.container_runtime == "colima+docker") {
      // Stop Colima first (no administrator needed).
      host_->Run(ColimaProgram(host_->Tools()), {"stop"},
                 kContainerCommandTimeout);
      if (ContainerResult uninstalled = BrewUninstall(
              " uninstall colima docker", "uninstall Colima and Docker");
          uninstalled.has_value()) {
        Add("Uninstalled Colima + Docker CLI via Homebrew.");
      } else {
        Add(base::StrCat({"Warning: could not uninstall Colima/Docker", kDash,
                          uninstalled.error()}));
      }
    } else if (ours.container_runtime == "apple-container") {
      if (ContainerResult uninstalled = BrewUninstall(
              " uninstall container", "uninstall Apple Container CLI");
          uninstalled.has_value()) {
        Add("Uninstalled Apple Container CLI via Homebrew.");
      } else {
        Add(base::StrCat({"Warning: could not uninstall Apple Container CLI",
                          kDash, uninstalled.error()}));
      }
    } else if (ours.container_runtime != "docker" &&
               ours.container_runtime != "none" &&
               !ours.container_runtime.empty()) {
      // "docker" is Linux's get.docker.com install; nothing on macOS.
      Add(base::StrCat({"Warning: unknown runtime \"", ours.container_runtime,
                        "\"", kDash, "skipping removal."}));
    }

    // Homebrew itself: never removed, only mentioned.
    if (!before.homebrew && ours.homebrew) {
      Add("Homebrew was installed by Magican but has NOT been removed (other "
          "apps may depend on it). To remove it manually, run: /bin/bash -c "
          "\"$(curl -fsSL "
          "https://raw.githubusercontent.com/Homebrew/install/HEAD/"
          "uninstall.sh)\"");
    }
  }

  // `brew uninstall` with administrator privileges, as Tauri runs it
  // (cleanup.rs:466-469,481-483), under RunWithAdmin's refusal of a
  // Homebrew path the root shell would split.
  ContainerResult BrewUninstall(std::string_view arguments,
                                std::string_view description) {
    return RunWithAdmin(
        [this](const std::string& script) {
          return host_->RunAdminScript(script);
        },
        FindBrewPath(host_->Tools()), "Homebrew", arguments, description);
  }

  // The native prefix (cleanup.rs:430-448): only the prefix this browser
  // would install to, holding MANIFEST.yaml.
  void RemoveNativePrefix(const base::FilePath& recorded) {
    const base::FilePath& expected = context_->install_prefix;
    if (expected.empty() || recorded != expected ||
        !IsFile(recorded.Append("MANIFEST.yaml"))) {
      Add(base::StrCat({"REFUSED to remove native backend files at ",
                        recorded.value(),
                        " because the installation identity did not "
                        "match."}));
      return;
    }
    const base::expected<DeletionTarget, DeletionRefusal> target =
        ResolveInstallPrefix(recorded, roots_);
    if (!target.has_value()) {
      Add(base::StrCat({"REFUSED to remove native backend files at ",
                        recorded.value(), " ",
                        DeletionRefusalReason(target.error()), "."}));
      return;
    }
    const DeletionResult deleted = Delete(*target, roots_);
    if (!deleted.ok) {
      Add(base::StrCat({"Warning: could not remove native backend files from ",
                        recorded.value(), kDash, deleted.error}));
      return;
    }
    Add(deleted.kept == 0 ? base::StrCat({"Removed native backend files from ",
                                          recorded.value(), "."})
                          : base::StrCat({"Removed native backend files from ",
                                          recorded.value(), ", except ",
                                          CountText(deleted.kept), "."}));
  }

  // The clean-quit marker (cleanup.rs:127-140); a missing one is fine.
  void RemoveQuitMarker() {
    const base::FilePath& marker = context_->quit_marker;
    if (marker.empty()) {
      return;
    }
    const base::expected<DeletionTarget, DeletionRefusal> target =
        ResolveFile(marker, roots_);
    if (!target.has_value()) {
      if (target.error() != DeletionRefusal::kNothingThere) {
        Add(base::StrCat({"REFUSED to remove ", marker.value(), " ",
                          DeletionRefusalReason(target.error()), "."}));
      }
      return;
    }
    const DeletionResult deleted = Delete(*target, roots_);
    if (deleted.ok) {
      Add(base::StrCat(
          {"Removed the desktop clean-quit marker ", marker.value(), "."}));
    } else if (!deleted.not_found) {
      Add(base::StrCat({"Warning: could not remove ", marker.value(), kDash,
                        deleted.error}));
    }
  }

  // remove_data_dirs (cleanup.rs:296-366): the paths actually removed.
  std::vector<base::FilePath> RemoveDataDirs() {
    std::vector<base::FilePath> removed;
    if (roots_.home.empty()) {
      Add(base::StrCat({"Warning: cannot determine home directory", kDash,
                        "skipped data dir removal."}));
      return removed;
    }
    for (const std::string& dir : manifest_->data_dirs) {
      const base::expected<DeletionTarget, DeletionRefusal> target =
          ResolveDataDir(dir, roots_);
      if (!target.has_value()) {
        if (target.error() != DeletionRefusal::kNothingThere) {
          Add(base::StrCat({"REFUSED to delete \"", dir, "\" ",
                            DeletionRefusalReason(target.error()), "."}));
        }
        continue;
      }
      // Only a folder the user saw in the review goes (cleanup.rs:369-375,
      // which removes the reviewed folders and nothing that appeared
      // since). One that the review refused, and that resolves now, was
      // never approved.
      const std::string path(target->path.value());
      if (!std::ranges::contains(approved_paths_, path)) {
        Add(base::StrCat({"Left \"", dir,
                          "\" in place: it was not among the reviewed data "
                          "folders."}));
        continue;
      }
      const DeletionResult deleted = Delete(*target, roots_);
      if (!deleted.ok) {
        Add(base::StrCat(
            {"Warning: could not remove \"", dir, "\"", kDash, deleted.error}));
        continue;
      }
      // As resolved: without trailing separators (self s5 r1 I1).
      const base::FilePath given =
          base::FilePath(dir).StripTrailingSeparators();
      if (target->kind == DeletionKind::kLink) {
        // Only the link went; what it points to is not "removed".
        removed.push_back(given);
        Add(base::StrCat({"Removed the link \"", dir,
                          "\"; the folder it points to was left in place."}));
        continue;
      }
      // A folder that kept something (a runtime root's run/, the links on
      // its route) is still there: pruned, not removed (X3 I5).
      std::vector<base::FilePath>& gone = deleted.kept == 0 ? removed : pruned_;
      gone.push_back(given);
      gone.push_back(target->path);
      Add(deleted.kept == 0
              ? base::StrCat({"Removed data directory \"", dir, "\"."})
              : base::StrCat({"Removed data directory \"", dir, "\", except ",
                              CountText(deleted.kept), "."}));
    }
    return removed;
  }

  // ensure_root_target (native_runtime.rs:1342-1368): a root that is a
  // symlink whose target was removed gets that target back, but only
  // inside the home directory.
  base::expected<void, std::string> EnsureRootTarget(
      const base::FilePath& root) {
    struct stat info = {};
    if (lstat(root.value().c_str(), &info) != 0 || !S_ISLNK(info.st_mode) ||
        base::PathExists(root)) {
      return base::ok();
    }
    base::FilePath link;
    if (!base::ReadSymbolicLink(root, &link)) {
      return base::unexpected(
          base::StrCat({"Could not read the link ", root.value(), ": ",
                        base::safe_strerror(errno)}));
    }
    const base::FilePath target =
        link.IsAbsolute() ? link : root.DirName().Append(link);
    if (target.ReferencesParent() || !IsStrictlyUnder(target, roots_.home)) {
      return base::unexpected(
          base::StrCat({"Could not recreate ", target.value(),
                        ": it is not inside the home directory"}));
    }
    if (!base::CreateDirectory(target)) {
      return base::unexpected(
          base::StrCat({"Could not recreate ", target.value(), ": ",
                        base::safe_strerror(errno)}));
    }
    return base::ok();
  }

  // reseed_and_start (native_runtime.rs:1381-1407).
  // `in_place`: the root is still there (X3 I5), so no link target is
  // recreated; its removed files are seeded again where it is.
  base::expected<void, std::string> ReseedAndStart(const base::FilePath& root,
                                                   bool in_place) {
    base::expected<void, std::string> seeded = base::ok();
    if (!in_place) {
      seeded = EnsureRootTarget(root);
    }
    if (seeded.has_value() && context_->install_prefix.empty()) {
      seeded = base::unexpected(
          std::string("Could not locate the native install prefix"));
    } else if (seeded.has_value()) {
      seeded = SeedRuntimeRoot(context_->install_prefix, root);
    }
    // clear_disable_override.
    host_->Launchctl().Run(EnableArgs(context_->uid));
    LaunchAgentResult started = base::unexpected(std::string(
        "not started: the runtime root has no magician-config.yaml"));
    if (seeded.has_value() || IsFile(root.Append("magician-config.yaml"))) {
      started = EnsureServiceStarted(host_->Launchctl(), context_->uid,
                                     context_->service_plist);
    }
    if (seeded.has_value()) {
      return started;
    }
    if (started.has_value()) {
      return base::unexpected(
          base::StrCat({"seeding failed (", seeded.error(),
                        "); the backend was started with the existing "
                        "config"}));
    }
    return base::unexpected(base::StrCat(
        {"seeding failed (", seeded.error(), "); ", started.error()}));
  }

  // cleanup.rs:153-173.
  // A root inside a removed folder is re-seeded as Tauri does. A root inside
  // a folder that kept entries (pruned, X3 I5) is not "removed" when it is
  // still a directory at its path, its run/ and the links on its route
  // kept: it is re-seeded in place and nothing is recreated, so no fresh
  // folder takes the place of the one holding its run/. When it went with
  // the rest of that folder, it is re-seeded as a removed one.
  void ReseedAndStartNative() {
    const bool removed =
        registered_root_ &&
        RootWasRemoved(*registered_root_, canonical_root_, removed_);
    const bool pruned =
        registered_root_ && !removed &&
        RootWasRemoved(*registered_root_, canonical_root_, pruned_);
    if (removed || pruned) {
      const std::string root = registered_root_->value();
      const bool in_place = pruned && base::DirectoryExists(*registered_root_);
      if (base::expected<void, std::string> reseeded =
              ReseedAndStart(*registered_root_, in_place);
          reseeded.has_value()) {
        Add(base::StrCat({"Re-seeded ", root, in_place ? " in place" : "",
                          " and started the native backend again."}));
      } else {
        Add(base::StrCat({"Warning: could not re-seed ", root,
                          " and start the native backend", kDash,
                          reseeded.error()}));
      }
      return;
    }
    if (LaunchAgentResult started = EnsureServiceStarted(
            host_->Launchctl(), context_->uid, context_->service_plist);
        started.has_value()) {
      Add("Started the native backend again.");
    } else {
      Add(base::StrCat({"Warning: could not start the native backend again",
                        kDash, started.error()}));
    }
  }

  // remove_manifest (manifest.rs:167-175): a missing manifest is removed.
  void RemoveManifest() {
    const base::expected<DeletionTarget, DeletionRefusal> target =
        ResolveFile(context_->manifest, roots_);
    std::string error;
    if (target.has_value()) {
      const DeletionResult deleted = Delete(*target, roots_);
      if (!deleted.ok && !deleted.not_found) {
        error = deleted.error;
      }
    } else if (target.error() != DeletionRefusal::kNothingThere) {
      error = base::StrCat({"refused ", DeletionRefusalReason(target.error())});
    }
    if (error.empty()) {
      Add("Removed install manifest.");
      return;
    }
    Add(base::StrCat({"Warning: could not remove manifest", kDash,
                      "failed to remove manifest: ", error}));
  }

  const raw_ref<const UninstallContext> context_;
  const raw_ref<UninstallHost> host_;
  const raw_ref<const InstallManifest> manifest_;
  const bool native_;
  // The context's roots and the registered root's run/.
  UninstallRoots roots_;
  std::optional<base::FilePath> registered_root_;
  std::optional<base::FilePath> canonical_root_;
  std::vector<base::FilePath> removed_;
  // Data folders that kept something, so they are still there (X3 I5).
  std::vector<base::FilePath> pruned_;
  // The reviewed data folders kRemoveDataDirs may delete; empty until
  // RunUninstall approves them, so nothing is deleted by default.
  std::vector<std::string> approved_paths_;
  std::vector<std::string> summary_;
};

}  // namespace

UninstallContext::UninstallContext() = default;
UninstallContext::UninstallContext(const UninstallContext&) = default;
UninstallContext& UninstallContext::operator=(const UninstallContext&) =
    default;
UninstallContext::~UninstallContext() = default;

UninstallContext SystemUninstallContext() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::FilePath home = HomeDirectory();
  const base::FilePath support = SupportDirectory(home);
  UninstallContext context;
  context.manifest = InstallManifestPath(home);
  context.install_prefix = InstallPrefix(home);
  context.service_plist = LaunchAgentPlistPath(home);
  context.legacy_plist = LegacyLaunchAgentPlistPath(home);
  context.quit_marker = DesktopQuitMarkerPath(
      base::Environment::Create()->GetVar("MAGICIAN_DESKTOP_QUIT_MARKER"),
      support);
  context.roots =
      UninstallRootsFor(home, support, base::apple::OuterBundlePath());
  // Every runtime root uninstall may meet keeps its run/ (X1 r2 I5):
  // runtime_root_dir() (environment, then magician.toml, then the
  // default), magician.toml's runtime_root when the environment overrides
  // it, and the default <home>/MagicianNotes. The service's registered
  // root is added when RunUninstall reads it.
  const RuntimeFacts facts = ReadRuntimeFacts();
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  ProtectRuntimeRoot(RuntimeRootDir(
                         [&env](std::string_view key) {
                           // GetVar takes a cstring_view, which needs a
                           // NUL-terminated string.
                           return env->GetVar(std::string(key));
                         },
                         facts.config, home, support),
                     &context.roots);
  if (!facts.config.runtime_root.empty()) {
    ProtectRuntimeRoot(base::FilePath(facts.config.runtime_root),
                       &context.roots);
  }
  if (!home.empty()) {
    ProtectRuntimeRoot(home.Append("MagicianNotes"), &context.roots);
  }
  context.uid = geteuid();
  return context;
}

SystemUninstallHost::SystemUninstallHost(
    std::optional<ContainerTool> container_tool)
    : launchctl_(std::make_unique<GroupedLaunchctlRunner>()) {
  if (container_tool) {
    container_ = std::make_unique<GroupedContainerCli>(
        *container_tool, ResolveToolProgram(*container_tool));
  }
}

SystemUninstallHost::~SystemUninstallHost() = default;

ContainerCli* SystemUninstallHost::ContainerRuntime() {
  return container_.get();
}

base::FilePath SystemUninstallHost::ToolProgram(ContainerTool tool) {
  return ResolveToolProgram(tool);
}

ToolResult SystemUninstallHost::Run(const base::FilePath& program,
                                    const std::vector<std::string>& args,
                                    base::TimeDelta timeout) {
  if (program.empty()) {
    return ToolResult();
  }
  ToolOptions options;
  options.new_process_group = true;
  return RunToolWith(program, args, timeout, options);
}

LaunchctlRunner& SystemUninstallHost::Launchctl() {
  return *launchctl_;
}

HostTools& SystemUninstallHost::Tools() {
  return tools_;
}

ToolResult SystemUninstallHost::RunAdminScript(const std::string& script) {
  return Run(base::FilePath("/usr/bin/osascript"), {"-e", script},
             kAdminScriptTimeout);
}

base::expected<std::vector<std::string>, std::string> UninstallDataPaths(
    const UninstallContext& context) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const std::optional<InstallManifest> manifest =
      ReadManifest(context.manifest);
  if (!manifest) {
    return base::unexpected(std::string(kNoManifestToReview));
  }
  // The registered root's run/ is protected for every step of the run, so
  // it is kept out of the review too (X1 r2 I5).
  UninstallRoots roots = context.roots;
  ProtectRegisteredRoot(context, &roots);
  if (AnyDataDirIsALinkOnARuntimeRoute(*manifest, roots)) {
    return base::unexpected(std::string(kLinkedDataFolderRefused));
  }
  return DeletableDataPaths(*manifest, roots);
}

base::expected<std::string, std::string> RunUninstall(
    const UninstallRequest& request,
    const UninstallContext& context,
    UninstallHost& host) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  // Before the manifest is read or anything stopped (commands.rs:1557-1560).
  if (UninstallModeRemovesData(request.mode) &&
      request.confirmation.value_or(std::string()) != kUninstallConfirmation) {
    return base::unexpected(std::string(kUninstallConfirmationRequired));
  }
  const std::optional<InstallManifest> manifest =
      ReadManifest(context.manifest);
  if (!manifest) {
    return base::unexpected(base::StrCat(
        {"No install manifest found", kDash, "nothing to uninstall."}));
  }
  base::expected<std::vector<UninstallStep>, std::string> plan =
      UninstallPlan(request.mode, manifest->runtime == kNativeRuntimeName,
                    !manifest->pre_existing.native_service);
  if (!plan.has_value()) {
    return base::unexpected(std::move(plan.error()));
  }
  Cleanup cleanup(context, host, *manifest);
  cleanup.ReadRegisteredRoot();
  if (std::ranges::contains(*plan, UninstallStep::kRemoveDataDirs)) {
    // Before the first step, so nothing is stopped or deleted: such a link
    // is never unlinked, and the run/ it leads to is never orphaned.
    if (cleanup.RecordsALinkOnARuntimeRoute()) {
      return base::unexpected(std::string(kLinkedDataFolderRefused));
    }
    // cleanup.rs:110-118: only the folders the user saw and approved, by
    // the list get_uninstall_data_paths answers now. A folder that appeared,
    // went, or is resolved differently since the review fails the whole
    // run, before any step.
    std::vector<std::string> paths =
        DeletableDataPaths(*manifest, cleanup.roots());
    if (!request.approved_data_paths ||
        *request.approved_data_paths != paths) {
      return base::unexpected(std::string(kDataFoldersChangedError));
    }
    // The same list binds the removal below: steps run before it, some
    // with an administrator prompt, and a recorded folder that appears or
    // resolves differently meanwhile is not one the user approved.
    cleanup.ApproveDataPaths(std::move(paths));
  }
  for (const UninstallStep step : *plan) {
    cleanup.Run(step);
  }
  return base::ok(cleanup.Summary());
}

}  // namespace magican::runtime
