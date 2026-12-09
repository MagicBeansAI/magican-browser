// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/uninstall_runner.h"

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "chrome/browser/magican/runtime/native_service.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/setup_records.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

using Args = std::vector<std::string>;

constexpr uid_t kUid = 501;
constexpr char kDash[] = " — ";
constexpr char kBrew[] = "/opt/homebrew/bin/brew";
constexpr char kColima[] = "/opt/homebrew/bin/colima";

// Answers every launchctl call with success, unless its verb fails.
class FakeLaunchctl : public LaunchctlRunner {
 public:
  FakeLaunchctl();
  ~FakeLaunchctl() override;

  LaunchctlResult Run(const Args& args) override {
    calls.push_back(args);
    if (on_run) {
      on_run(args);
    }
    const auto failure = failing.find(args.empty() ? "" : args.front());
    if (failure != failing.end()) {
      return {false, failure->second};
    }
    return {true, ""};
  }

  std::vector<Args> calls;
  std::map<std::string, std::string> failing;
  // Called for every call before it is answered: a test's way to change the
  // disk while a run is under way.
  std::function<void(const Args&)> on_run;
};
FakeLaunchctl::FakeLaunchctl() = default;
FakeLaunchctl::~FakeLaunchctl() = default;

class FakeCli : public ContainerCli {
 public:
  FakeCli();
  ~FakeCli() override;

  ContainerTool tool() const override { return ContainerTool::kDocker; }
  ToolResult Run(const Args& args, base::TimeDelta timeout) override {
    calls.push_back(args);
    ToolResult result;
    result.launched = true;
    result.exit_code = succeed ? 0 : 1;
    return result;
  }

  std::vector<Args> calls;
  bool succeed = true;
};
FakeCli::FakeCli() = default;
FakeCli::~FakeCli() = default;

class FakeTools : public HostTools {
 public:
  FakeTools();
  ~FakeTools() override;

  bool IsFile(const base::FilePath& path) override {
    return files.contains(path.value());
  }
  bool IsExecutable(const base::FilePath& path) override {
    return files.contains(path.value());
  }
  std::optional<std::string> PathEnv() override { return std::nullopt; }
  ToolResult InstallFormula(const base::FilePath& brew,
                            std::string_view formula) override {
    ADD_FAILURE() << "uninstall installs nothing";
    return ToolResult();
  }

  std::set<std::string> files;
};
FakeTools::FakeTools() = default;
FakeTools::~FakeTools() = default;

ToolResult Exited(int code, std::string err = std::string()) {
  ToolResult result;
  result.launched = true;
  result.exit_code = code;
  result.err = std::move(err);
  return result;
}

class FakeHost : public UninstallHost {
 public:
  FakeHost();
  ~FakeHost() override;

  ContainerCli* ContainerRuntime() override {
    return has_runtime ? &cli : nullptr;
  }
  base::FilePath ToolProgram(ContainerTool tool) override {
    return base::FilePath(tool == ContainerTool::kDocker
                              ? "/usr/local/bin/docker"
                              : "/usr/local/bin/container");
  }
  ToolResult Run(const base::FilePath& program,
                 const Args& args,
                 base::TimeDelta timeout) override {
    Args call = {program.value()};
    call.insert(call.end(), args.begin(), args.end());
    runs.push_back(call);
    const auto answer = answers.find(program.value());
    return answer == answers.end() ? Exited(0) : answer->second;
  }
  LaunchctlRunner& Launchctl() override { return launchctl; }
  HostTools& Tools() override { return tools; }
  ToolResult RunAdminScript(const std::string& script) override {
    admin_scripts.push_back(script);
    return admin;
  }

  bool has_runtime = true;
  FakeCli cli;
  FakeLaunchctl launchctl;
  FakeTools tools;
  std::vector<Args> runs;
  std::map<std::string, ToolResult> answers;
  std::vector<std::string> admin_scripts;
  ToolResult admin = Exited(0);
};
FakeHost::FakeHost() = default;
FakeHost::~FakeHost() = default;

// A home on disk with the support folder's protected run/ and a data
// folder, and the context uninstall would resolve for it.
class MagicanUninstallRunnerTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(home_dir_.CreateUniqueTempDir());
    ASSERT_TRUE(outside_dir_.CreateUniqueTempDir());
    home_ = base::MakeAbsoluteFilePath(home_dir_.GetPath());
    outside_ = base::MakeAbsoluteFilePath(outside_dir_.GetPath());
    support_ = SupportDirectory(home_);
    notes_ = home_.Append("MagicianNotes");
    Write(support_.Append("run").Append("runtime-lifecycle.owner"), "browser");
    Write(support_.Append("run").Append("settings.sock"), "");
    Write(notes_.Append("magician-config.yaml"), "config");
    Write(notes_.Append("run").Append("host-gateway.owner"), "browser");
    context_.manifest = InstallManifestPath(home_);
    context_.install_prefix = home_.Append(".magician");
    context_.service_plist = LaunchAgentPlistPath(home_);
    context_.legacy_plist = LegacyLaunchAgentPlistPath(home_);
    context_.quit_marker = support_.Append("desktop-app.quit");
    context_.roots = UninstallRootsFor(home_, support_, base::FilePath());
    context_.uid = kUid;
    host_.tools.files = {kBrew, kColima};
  }

  void Write(const base::FilePath& path, std::string_view contents) {
    ASSERT_TRUE(base::CreateDirectory(path.DirName()));
    ASSERT_TRUE(base::WriteFile(path, contents));
  }

  void WriteManifest(const InstallManifest& manifest) {
    ASSERT_TRUE(WriteInstallManifest(context_.manifest, manifest).has_value());
  }

  InstallManifest ContainerManifest() {
    InstallManifest manifest = ContainerInstallManifest(
        "2026-12-02T00:00:00Z", "Docker", "ghcr.io/o/app:latest", "magician",
        PreExistingState{false, false, false, false},
        /*homebrew_available=*/true, notes_);
    manifest.installed_by_us.launch_agent = true;
    return manifest;
  }

  InstallManifest NativeManifest(bool service_ours) {
    return NativeInstallManifest(
        "2026-12-02T00:00:00Z", context_.install_prefix, "0.1.92",
        PreExistingState{true, true, false, !service_ours}, notes_);
  }

  void WriteServicePlist() {
    Write(context_.service_plist,
          RenderMacosService(context_.install_prefix, notes_, {},
                             "/usr/bin:/bin"));
  }

  // This Mac's reviewed uninstall (Settings.svelte:1347-1351): the word
  // typed, and the data folders get_uninstall_data_paths answers now.
  UninstallRequest Reviewed(std::string_view mode) {
    UninstallRequest request;
    request.mode = std::string(mode);
    const base::expected<std::vector<std::string>, std::string> paths =
        UninstallDataPaths(context_);
    if (paths.has_value()) {
      request.confirmation = std::string(kUninstallConfirmation);
      request.approved_data_paths = paths.value();
    }
    return request;
  }

  // `mode` with the word typed and no review.
  UninstallRequest Worded(std::string_view mode) {
    UninstallRequest request;
    request.mode = std::string(mode);
    request.confirmation = std::string(kUninstallConfirmation);
    return request;
  }

  std::string Run(std::string_view mode) {
    const base::expected<std::string, std::string> result =
        RunUninstall(Reviewed(mode), context_, host_);
    EXPECT_TRUE(result.has_value()) << result.error();
    return result.value_or(std::string());
  }

  // Nothing was stopped, uninstalled or asked for: the run never began.
  bool NothingRan() const {
    return host_.cli.calls.empty() && host_.runs.empty() &&
           host_.launchctl.calls.empty() && host_.admin_scripts.empty();
  }

  bool StillProtected() {
    return base::PathExists(
               support_.Append("run").Append("runtime-lifecycle.owner")) &&
           base::PathExists(support_.Append("run").Append("settings.sock")) &&
           base::PathExists(notes_.Append("run").Append("host-gateway.owner"));
  }

  base::ScopedTempDir home_dir_;
  base::ScopedTempDir outside_dir_;
  base::FilePath home_;
  base::FilePath outside_;
  base::FilePath support_;
  base::FilePath notes_;
  UninstallContext context_;
  FakeHost host_;
};

TEST_F(MagicanUninstallRunnerTest, NoManifestOrAnUnknownModeIsAnError) {
  EXPECT_EQ(
      RunUninstall(Worded(kUninstallToolsAndData), context_, host_).error(),
      base::StrCat(
          {"No install manifest found", kDash, "nothing to uninstall."}));
  Write(context_.manifest, "{not json");
  EXPECT_FALSE(
      RunUninstall(Worded(kUninstallOnlyData), context_, host_).has_value());
  WriteManifest(ContainerManifest());
  UninstallRequest unknown;
  unknown.mode = "everything";
  EXPECT_EQ(RunUninstall(unknown, context_, host_).error(),
            "Unknown cleanup mode \"everything\". Expected: tools-and-data, "
            "only-tools, only-data");
  EXPECT_TRUE(host_.cli.calls.empty());
  EXPECT_TRUE(base::PathExists(notes_.Append("magician-config.yaml")));
}

// commands.rs:1557-1560 and cleanup.rs:110-118, This Mac's contract
// (Settings.svelte:1341-1351): a mode that removes data needs the word the
// user typed and exactly the review get_uninstall_data_paths answered.
// Without either the run fails before its first step: nothing is stopped,
// uninstalled or deleted. only-tools removes no data and needs neither.
TEST_F(MagicanUninstallRunnerTest, DataFoldersNeedTheWordAndTheReview) {
  WriteManifest(ContainerManifest());
  for (std::string_view mode : {kUninstallToolsAndData, kUninstallOnlyData}) {
    const std::vector<std::string> paths =
        UninstallDataPaths(context_).value();
    ASSERT_EQ(paths, (std::vector<std::string>{notes_.value()}));

    // Without the word, whatever the review says.
    UninstallRequest request;
    request.mode = std::string(mode);
    request.approved_data_paths = paths;
    EXPECT_EQ(RunUninstall(request, context_, host_),
              base::unexpected(std::string(kUninstallConfirmationRequired)))
        << mode;
    // Mistyped: any other spelling is missing.
    for (const char* wrong : {"delete", "DELETE ", "DELETE\n", ""}) {
      request.confirmation = wrong;
      EXPECT_EQ(RunUninstall(request, context_, host_),
                base::unexpected(std::string(kUninstallConfirmationRequired)))
          << mode << ":" << wrong;
    }
    request.confirmation = std::string(kUninstallConfirmation);

    // With the word and no review.
    request.approved_data_paths.reset();
    EXPECT_EQ(RunUninstall(request, context_, host_),
              base::unexpected(std::string(kDataFoldersChangedError)))
        << mode;
    // With a review of something else: fewer folders, an extra one, or the
    // right folder twice.
    request.approved_data_paths = std::vector<std::string>();
    EXPECT_EQ(RunUninstall(request, context_, host_),
              base::unexpected(std::string(kDataFoldersChangedError)))
        << mode;
    request.approved_data_paths = paths;
    request.approved_data_paths->push_back(home_.Append("Other").value());
    EXPECT_EQ(RunUninstall(request, context_, host_),
              base::unexpected(std::string(kDataFoldersChangedError)))
        << mode;
    request.approved_data_paths = paths;
    request.approved_data_paths->push_back(notes_.value());
    EXPECT_EQ(RunUninstall(request, context_, host_),
              base::unexpected(std::string(kDataFoldersChangedError)))
        << mode;
  }
  EXPECT_TRUE(NothingRan());
  EXPECT_TRUE(base::PathExists(notes_.Append("magician-config.yaml")));
  EXPECT_TRUE(base::PathExists(context_.manifest));
  EXPECT_TRUE(StillProtected());

  // only-tools: the word and the review are not asked for either way.
  UninstallRequest tools;
  tools.mode = kUninstallOnlyTools;
  EXPECT_TRUE(RunUninstall(tools, context_, host_).has_value());
  EXPECT_EQ(host_.cli.calls,
            (std::vector<Args>{{"stop", "magician"}, {"rm", "magician"}}));
  EXPECT_TRUE(base::PathExists(notes_.Append("magician-config.yaml")));
  EXPECT_TRUE(base::PathExists(context_.manifest));
}

// The review binds the removal. The steps before kRemoveDataDirs take time,
// an administrator prompt among them, and a recorded folder that was
// missing when the review was taken can appear meanwhile: a backend that is
// still running recreates its data folder. It is not one the user approved,
// so it is left in place and reported; the approved folder still goes.
TEST_F(MagicanUninstallRunnerTest, AFolderThatAppearsAfterTheReviewIsKept) {
  InstallManifest manifest = ContainerManifest();
  manifest.data_dirs = {home_.Append("Missing").value(), notes_.value()};
  WriteManifest(manifest);
  Write(context_.legacy_plist, "<plist/>");
  // The launch agent is unloaded two steps before the data folders go.
  const base::FilePath appeared = home_.Append("Missing");
  host_.launchctl.on_run = [appeared](const Args& args) {
    if (args.front() == "unload") {
      base::CreateDirectory(appeared);
      base::WriteFile(appeared.Append("keep.txt"), "keep");
    }
  };

  const std::string summary = Run(kUninstallToolsAndData);
  EXPECT_NE(summary.find(base::StrCat({"Left \"", appeared.value(),
                                       "\" in place: it was not among the "
                                       "reviewed data folders."})),
            std::string::npos)
      << summary;
  EXPECT_TRUE(base::PathExists(appeared.Append("keep.txt")));
  EXPECT_FALSE(base::PathExists(notes_.Append("magician-config.yaml")));
  EXPECT_TRUE(StillProtected());
}

// cleanup.rs:110-118: a review is only good for the folders it was taken
// on. A folder added to the manifest after the user saw it fails the run
// with nothing touched; the new review, approved, runs.
TEST_F(MagicanUninstallRunnerTest, AReviewOfOtherFoldersIsRefused) {
  WriteManifest(ContainerManifest());
  const std::vector<std::string> reviewed =
      UninstallDataPaths(context_).value();
  ASSERT_EQ(reviewed, (std::vector<std::string>{notes_.value()}));

  const base::FilePath other = home_.Append("Other");
  Write(other.Append("keep.txt"), "keep");
  InstallManifest manifest = ContainerManifest();
  manifest.data_dirs.push_back(other.value());
  WriteManifest(manifest);

  UninstallRequest request;
  request.mode = kUninstallToolsAndData;
  request.confirmation = std::string(kUninstallConfirmation);
  request.approved_data_paths = reviewed;
  EXPECT_EQ(RunUninstall(request, context_, host_),
            base::unexpected(std::string(kDataFoldersChangedError)));
  EXPECT_TRUE(NothingRan());
  EXPECT_TRUE(base::PathExists(other.Append("keep.txt")));
  EXPECT_TRUE(base::PathExists(notes_.Append("magician-config.yaml")));
  EXPECT_TRUE(base::PathExists(context_.manifest));

  request.approved_data_paths = UninstallDataPaths(context_).value();
  EXPECT_EQ(*request.approved_data_paths,
            (std::vector<std::string>{notes_.value(), other.value()}));
  EXPECT_TRUE(RunUninstall(request, context_, host_).has_value());
  EXPECT_FALSE(base::PathExists(other.Append("keep.txt")));
  EXPECT_FALSE(base::PathExists(notes_.Append("magician-config.yaml")));
}

// get_uninstall_data_paths (cleanup.rs:297-300): what a data-removing
// uninstall would delete now. A folder that is missing, outside home or
// never deleted is left out, as nothing removes it; a link is spelled by
// its own location, never by what it points to (self s5 r1 I1). Only a
// read: nothing is stopped, removed or written.
TEST_F(MagicanUninstallRunnerTest, TheReviewListsWhatWouldBeRemoved) {
  EXPECT_EQ(UninstallDataPaths(context_),
            base::unexpected(std::string(kNoManifestToReview)));
  Write(context_.manifest, "{not json");
  EXPECT_FALSE(UninstallDataPaths(context_).has_value());

  InstallManifest manifest = ContainerManifest();
  Write(outside_.Append("data").Append("keep.txt"), "keep");
  const base::FilePath target = outside_.Append("elsewhere");
  Write(target.Append("keep.txt"), "keep");
  ASSERT_TRUE(base::CreateSymbolicLink(target, home_.Append("Linked")));
  manifest.data_dirs = {notes_.value(),
                        home_.Append("Missing").value(),
                        outside_.Append("data").value(),
                        support_.value(),
                        home_.Append("Linked").value()};
  WriteManifest(manifest);
  EXPECT_EQ(UninstallDataPaths(context_),
            (std::vector<std::string>{notes_.value(),
                                      home_.Append("Linked").value()}));
  EXPECT_TRUE(NothingRan());
  EXPECT_TRUE(base::PathExists(notes_.Append("magician-config.yaml")));
  EXPECT_TRUE(base::PathExists(target.Append("keep.txt")));
  EXPECT_TRUE(base::PathExists(outside_.Append("data").Append("keep.txt")));
  EXPECT_TRUE(base::IsLink(home_.Append("Linked")));
  EXPECT_TRUE(StillProtected());

  // With no recorded folder left, the review is empty and still a review:
  // an approved empty list runs, and nothing of the data is touched.
  manifest.data_dirs = {home_.Append("Missing").value()};
  WriteManifest(manifest);
  const std::vector<std::string> empty =
      UninstallDataPaths(context_).value();
  EXPECT_TRUE(empty.empty());
  UninstallRequest request;
  request.mode = kUninstallOnlyData;
  request.confirmation = std::string(kUninstallConfirmation);
  request.approved_data_paths = empty;
  EXPECT_TRUE(RunUninstall(request, context_, host_).has_value());
  EXPECT_EQ(host_.cli.calls,
            (std::vector<Args>{{"stop", "magician"}, {"rm", "magician"}}));
  EXPECT_TRUE(base::PathExists(context_.manifest));
}

// tools-and-data for a container install Desktop made, step for step.
TEST_F(MagicanUninstallRunnerTest, ToolsAndDataForTheManagedContainer) {
  WriteManifest(ContainerManifest());
  Write(context_.legacy_plist, "<plist/>");
  Write(context_.quit_marker, "quit-from=tray-menu");
  const std::string summary = Run(kUninstallToolsAndData);

  EXPECT_EQ(host_.cli.calls,
            (std::vector<Args>{{"stop", "magician"}, {"rm", "magician"}}));
  EXPECT_EQ(host_.runs, (std::vector<Args>{{"/usr/local/bin/docker", "rmi",
                                            "ghcr.io/o/app:latest"},
                                           {kColima, "stop"}}));
  EXPECT_EQ(host_.launchctl.calls,
            (std::vector<Args>{{"unload", context_.legacy_plist.value()}}));
  ASSERT_EQ(host_.admin_scripts.size(), 1u);
  EXPECT_EQ(host_.admin_scripts[0],
            "do shell script \"/opt/homebrew/bin/brew uninstall colima "
            "docker\" with administrator privileges with prompt \"Magican "
            "needs to uninstall Colima and Docker\"");
  EXPECT_EQ(
      summary,
      base::JoinString(
          {"Stopped container \"magician\".", "Removed container \"magician\".",
           "Removed container image \"ghcr.io/o/app:latest\".",
           "Removed macOS launch agent.",
           "Uninstalled Colima + Docker CLI via Homebrew.",
           "Homebrew was installed by Magican but has NOT been removed "
           "(other apps may depend on it). To remove it manually, run: "
           "/bin/bash -c \"$(curl -fsSL "
           "https://raw.githubusercontent.com/Homebrew/install/HEAD/"
           "uninstall.sh)\"",
           base::StrCat({"Removed the desktop clean-quit marker ",
                         context_.quit_marker.value(), "."}),
           base::StrCat({"Removed data directory \"", notes_.value(),
                         "\", except 1 protected item."}),
           "Removed install manifest."},
          "\n"));
  EXPECT_FALSE(base::PathExists(context_.legacy_plist));
  EXPECT_FALSE(base::PathExists(context_.quit_marker));
  EXPECT_FALSE(base::PathExists(notes_.Append("magician-config.yaml")));
  EXPECT_FALSE(base::PathExists(context_.manifest));
  EXPECT_TRUE(StillProtected());
}

// only-tools keeps the data folder and the manifest (cleanup.rs:59-65).
TEST_F(MagicanUninstallRunnerTest, OnlyToolsKeepsTheDataAndTheManifest) {
  InstallManifest manifest = ContainerManifest();
  manifest.installed_by_us.launch_agent = false;
  manifest.installed_by_us.homebrew = false;
  manifest.installed_by_us.container_runtime = "apple-container";
  WriteManifest(manifest);
  host_.has_runtime = false;
  host_.answers["/usr/local/bin/docker"] = Exited(1, "no docker");
  host_.answers["/usr/local/bin/container"] =
      Exited(1, "Error: image not found\nmore detail");
  const std::string summary = Run(kUninstallOnlyTools);
  EXPECT_EQ(summary, base::JoinString(
                         {base::StrCat({"No container runtime available", kDash,
                                        "skipping container removal."}),
                          base::StrCat({"Warning: could not remove image "
                                        "\"ghcr.io/o/app:latest\"",
                                        kDash, "Error: image not found"}),
                          "Uninstalled Apple Container CLI via Homebrew."},
                         "\n"));
  EXPECT_TRUE(base::PathExists(notes_.Append("magician-config.yaml")));
  EXPECT_TRUE(base::PathExists(context_.manifest));
  EXPECT_TRUE(StillProtected());
}

// The administrator prompt never gets a Homebrew path it cannot carry, and
// a pre-existing runtime is left alone.
TEST_F(MagicanUninstallRunnerTest, HomebrewUninstallIsRefusedOrSkipped) {
  host_.tools.files.clear();
  WriteManifest(ContainerManifest());
  const std::string summary = Run(kUninstallOnlyTools);
  EXPECT_TRUE(host_.admin_scripts.empty());
  EXPECT_NE(summary.find(base::StrCat(
                {"Warning: could not uninstall Colima/Docker", kDash,
                 "Failed to uninstall Colima and Docker: the Homebrew path "
                 "cannot be passed to the administrator prompt"})),
            std::string::npos)
      << summary;

  InstallManifest present = ContainerManifest();
  present.pre_existing.container_runtime = true;
  WriteManifest(present);
  EXPECT_NE(Run(kUninstallOnlyTools)
                .find(base::StrCat({"Container runtime was pre-existing", kDash,
                                    "left in place."})),
            std::string::npos);
  EXPECT_TRUE(host_.admin_scripts.empty());
}

// only-data with Desktop's own native service: stop, remove, re-seed the
// root the service uses, start again (cleanup.rs:66-71,153-173).
TEST_F(MagicanUninstallRunnerTest, OnlyDataReseedsAndRestartsOurService) {
  WriteManifest(NativeManifest(/*service_ours=*/true));
  WriteServicePlist();
  const std::string summary = Run(kUninstallOnlyData);
  EXPECT_EQ(summary,
            base::JoinString(
                {"Stopped the native backend before removing its data.",
                 base::StrCat({"Removed data directory \"", notes_.value(),
                               "\", except 1 protected item."}),
                 // The root kept its run/, so it is still there: re-seeded
                 // in place (X3 I5).
                 base::StrCat({"Re-seeded ", notes_.value(),
                               " in place and started the native backend "
                               "again."})},
                "\n"));
  EXPECT_EQ(
      host_.launchctl.calls,
      (std::vector<Args>{DisableArgs(kUid), BootoutArgs(kUid), EnableArgs(kUid),
                         EnableArgs(kUid), KickstartArgs(kUid, false)}));
  EXPECT_TRUE(host_.cli.calls.empty());
  EXPECT_FALSE(base::PathExists(notes_.Append("magician-config.yaml")));
  EXPECT_TRUE(base::DirectoryExists(notes_.Append("logs")));
  EXPECT_TRUE(base::PathExists(context_.service_plist));
  EXPECT_TRUE(base::PathExists(context_.manifest));
  EXPECT_TRUE(StillProtected());
}

// X3 I5: the registered root is reached through two links, Data/a -> b and
// Data/b -> Data/real. Both stay, so the root's path still reaches its
// real run/, and the root, pruned but still there, is re-seeded in place:
// no fresh folder replaces the one that holds its run/.
TEST_F(MagicanUninstallRunnerTest, ATwoHopRegisteredRootIsReseededInPlace) {
  const base::FilePath data = home_.Append("Data");
  const base::FilePath real_root = data.Append("real").Append("root");
  Write(real_root.Append("run").Append("host-gateway.owner"), "browser");
  Write(real_root.Append("magician-config.yaml"), "config");
  Write(data.Append("other.txt"), "x");
  ASSERT_TRUE(base::CreateSymbolicLink(data.Append("real"), data.Append("b")));
  ASSERT_TRUE(base::CreateSymbolicLink(base::FilePath("b"), data.Append("a")));
  const base::FilePath root = data.Append("a").Append("root");
  WriteManifest(NativeInstallManifest(
      "2026-12-02T00:00:00Z", context_.install_prefix, "0.1.92",
      PreExistingState{true, true, false, false}, data));
  Write(context_.service_plist,
        RenderMacosService(context_.install_prefix, root, {}, "/usr/bin:/bin"));
  const std::string summary = Run(kUninstallOnlyData);
  EXPECT_NE(
      summary.find(base::StrCat({"Removed data directory \"", data.value(),
                                 "\", except 3 protected items."})),
      std::string::npos)
      << summary;
  EXPECT_NE(summary.find(base::StrCat(
                {"Re-seeded ", root.value(),
                 " in place and started the native backend again."})),
            std::string::npos)
      << summary;
  EXPECT_TRUE(base::IsLink(data.Append("a")));
  EXPECT_TRUE(base::IsLink(data.Append("b")));
  EXPECT_TRUE(
      base::PathExists(root.Append("run").Append("host-gateway.owner")));
  EXPECT_TRUE(
      base::PathExists(real_root.Append("run").Append("host-gateway.owner")));
  EXPECT_FALSE(base::PathExists(data.Append("other.txt")));
  EXPECT_TRUE(StillProtected());
}

// C1 15:30: the registered root is Data/a/root, reached through
// Data/a -> b and Data/b -> Data/real, and the manifest records Data/b, the
// second hop, as a data folder. Unlinking it would orphan the root's run/,
// so the run is refused before its first step: no container stop or
// removal, no image, no marker or manifest removed, no link touched.
// only-tools, which removes no data folder, still runs.
TEST_F(MagicanUninstallRunnerTest, ALinkedDataFolderOnARootsRouteFailsTheRun) {
  const base::FilePath data = home_.Append("Data");
  const base::FilePath real_root = data.Append("real").Append("root");
  Write(real_root.Append("run").Append("host-gateway.owner"), "browser");
  Write(real_root.Append("magician-config.yaml"), "config");
  ASSERT_TRUE(base::CreateSymbolicLink(data.Append("real"), data.Append("b")));
  ASSERT_TRUE(base::CreateSymbolicLink(base::FilePath("b"), data.Append("a")));
  const base::FilePath root = data.Append("a").Append("root");
  Write(context_.service_plist,
        RenderMacosService(context_.install_prefix, root, {}, "/usr/bin:/bin"));
  Write(context_.quit_marker, "quit-from=tray-menu");
  WriteManifest(ContainerInstallManifest(
      "2026-12-02T00:00:00Z", "Docker", "ghcr.io/o/app:latest", "magician",
      PreExistingState{false, false, false, false},
      /*homebrew_available=*/true, data.Append("b")));

  // The review refuses the same way, so This Mac never offers to approve
  // it; a call with the word typed and no review is refused before the
  // review is even compared.
  EXPECT_EQ(UninstallDataPaths(context_),
            base::unexpected(std::string(kLinkedDataFolderRefused)));
  for (std::string_view mode : {kUninstallToolsAndData, kUninstallOnlyData}) {
    EXPECT_EQ(RunUninstall(Worded(mode), context_, host_),
              base::unexpected(std::string(kLinkedDataFolderRefused)))
        << mode;
  }
  EXPECT_TRUE(host_.cli.calls.empty());
  EXPECT_TRUE(host_.runs.empty());
  EXPECT_TRUE(host_.launchctl.calls.empty());
  EXPECT_TRUE(host_.admin_scripts.empty());
  EXPECT_TRUE(base::PathExists(context_.quit_marker));
  EXPECT_TRUE(base::PathExists(context_.manifest));
  EXPECT_TRUE(base::IsLink(data.Append("a")));
  EXPECT_TRUE(base::IsLink(data.Append("b")));
  EXPECT_TRUE(
      base::PathExists(root.Append("run").Append("host-gateway.owner")));
  EXPECT_TRUE(base::PathExists(root.Append("magician-config.yaml")));
  EXPECT_TRUE(StillProtected());

  // only-tools removes no data folder, so it still runs.
  Run(kUninstallOnlyTools);
  EXPECT_FALSE(host_.cli.calls.empty());
  EXPECT_TRUE(base::IsLink(data.Append("b")));
}

// X1 r2 I5: a recorded data folder above the service's registered runtime
// root loses everything but that root's run/, however deep it is nested.
TEST_F(MagicanUninstallRunnerTest, ADataFolderAboveTheRegisteredRootKeepsRun) {
  const base::FilePath data = home_.Append("Data");
  const base::FilePath root = data.Append("nested").Append("root");
  Write(root.Append("run").Append("host-gateway.owner"), "browser");
  Write(root.Append("run").Append("edge-client.lock"), "");
  Write(root.Append("magician-config.yaml"), "config");
  Write(data.Append("other.txt"), "x");
  WriteManifest(ContainerInstallManifest(
      "2026-12-02T00:00:00Z", "Docker", "ghcr.io/o/app:latest", "magician",
      PreExistingState{false, false, false, false},
      /*homebrew_available=*/true, data));
  Write(context_.service_plist,
        RenderMacosService(context_.install_prefix, root, {}, "/usr/bin:/bin"));
  const std::string summary = Run(kUninstallOnlyData);
  EXPECT_NE(
      summary.find(base::StrCat({"Removed data directory \"", data.value(),
                                 "\", except 1 protected item."})),
      std::string::npos)
      << summary;
  EXPECT_TRUE(
      base::PathExists(root.Append("run").Append("host-gateway.owner")));
  EXPECT_TRUE(base::PathExists(root.Append("run").Append("edge-client.lock")));
  EXPECT_FALSE(base::PathExists(root.Append("magician-config.yaml")));
  EXPECT_FALSE(base::PathExists(data.Append("other.txt")));
  EXPECT_TRUE(StillProtected());
}

TEST_F(MagicanUninstallRunnerTest, ProtectsRegisteredIpcAfterOverrideChanges) {
  // A short home also keeps the registered socket within the Darwin limit.
  const base::FilePath data = home_.Append("d");
  const base::FilePath previous = data.Append("i");
  const base::FilePath current = home_.Append("new-ipc");
  Write(previous.Append("active"), "fixture");
  Write(data.Append("other.txt"), "delete");
  context_.roots =
      UninstallRootsFor(home_, support_, base::FilePath(), current);
  WriteManifest(ContainerInstallManifest(
      "2026-12-02T00:00:00Z", "Docker", "ghcr.io/o/app:latest", "magician",
      PreExistingState{false, false, false, false}, true, data));
  const auto registration = RenderMacosService(context_.install_prefix, notes_,
                                               {}, "/usr/bin:/bin", previous);
  ASSERT_EQ(PrivateRunDirFromPlist(registration), previous);
  Write(context_.service_plist, registration);

  auto paths = UninstallDataPaths(context_);
  ASSERT_TRUE(paths.has_value());
  EXPECT_EQ(*paths, std::vector<std::string>({data.value()}));
  Run(kUninstallOnlyData);
  EXPECT_TRUE(base::PathExists(previous.Append("active")));
  EXPECT_FALSE(base::PathExists(data.Append("other.txt")));
}

// A service that predates Desktop is never touched.
TEST_F(MagicanUninstallRunnerTest, OnlyDataLeavesAForeignServiceRunning) {
  WriteManifest(NativeManifest(/*service_ours=*/false));
  const std::string summary = Run(kUninstallOnlyData);
  EXPECT_EQ(summary,
            base::JoinString(
                {"Warning: the native backend service existed before Desktop "
                 "setup and was left running; its data was removed under it.",
                 base::StrCat({"Removed data directory \"", notes_.value(),
                               "\", except 1 protected item."})},
                "\n"));
  EXPECT_TRUE(host_.launchctl.calls.empty());
}

// tools-and-data for the native install: unregister, then the prefix only
// when it is the one this browser would install to.
TEST_F(MagicanUninstallRunnerTest, ToolsAndDataForTheNativeInstall) {
  WriteManifest(NativeManifest(/*service_ours=*/true));
  WriteServicePlist();
  Write(context_.install_prefix.Append("MANIFEST.yaml"), "version: 1");
  Write(context_.install_prefix.Append("magician.bin"), "x");
  const std::string summary = Run(kUninstallToolsAndData);
  EXPECT_EQ(summary,
            base::JoinString(
                {"Removed the native backend startup service.",
                 base::StrCat({"Removed native backend files from ",
                               context_.install_prefix.value(), "."}),
                 base::StrCat({"Removed data directory \"", notes_.value(),
                               "\", except 1 protected item."}),
                 "Removed install manifest."},
                "\n"));
  EXPECT_EQ(host_.launchctl.calls,
            (std::vector<Args>{DisableArgs(kUid), BootoutArgs(kUid),
                               EnableArgs(kUid)}));
  EXPECT_FALSE(base::PathExists(context_.service_plist));
  EXPECT_FALSE(base::PathExists(context_.install_prefix));
  EXPECT_TRUE(host_.cli.calls.empty());
  EXPECT_TRUE(StillProtected());
}

TEST_F(MagicanUninstallRunnerTest, ANativePrefixOfAnotherIdentityIsKept) {
  const base::FilePath other = outside_.Append("prefix");
  Write(other.Append("MANIFEST.yaml"), "version: 1");
  InstallManifest manifest = NativeManifest(/*service_ours=*/false);
  manifest.installed_by_us.native_prefix = other.value();
  WriteManifest(manifest);
  const std::string summary = Run(kUninstallOnlyTools);
  EXPECT_EQ(summary,
            base::JoinString(
                {base::StrCat({"Native backend startup service existed before "
                               "Desktop setup",
                               kDash, "left in place."}),
                 base::StrCat({"REFUSED to remove native backend files at ",
                               other.value(),
                               " because the installation identity did not "
                               "match."})},
                "\n"));
  EXPECT_TRUE(base::PathExists(other.Append("MANIFEST.yaml")));
  EXPECT_TRUE(host_.launchctl.calls.empty());
}

// Refusals are reported, nothing refused is deleted, and the steps after
// them still run.
TEST_F(MagicanUninstallRunnerTest, RefusedDataFoldersAreReportedAndKept) {
  Write(outside_.Append("data").Append("keep.txt"), "keep");
  InstallManifest manifest = ContainerManifest();
  manifest.installed_by_us.launch_agent = false;
  manifest.data_dirs = {outside_.Append("data").value(), home_.value(),
                        support_.value(), notes_.value()};
  WriteManifest(manifest);
  const std::string summary = Run(kUninstallOnlyData);
  EXPECT_EQ(
      summary,
      base::JoinString(
          {"Stopped container \"magician\".", "Removed container \"magician\".",
           base::StrCat({"REFUSED to delete \"",
                         outside_.Append("data").value(),
                         "\" (not under home directory)."}),
           base::StrCat({"REFUSED to delete \"", home_.value(),
                         "\" (not under home directory)."}),
           base::StrCat({"REFUSED to delete \"", support_.value(),
                         "\" (Magican never deletes owner markers, locks, "
                         "sockets or app bundles)."}),
           base::StrCat({"Removed data directory \"", notes_.value(),
                         "\", except 1 protected item."})},
          "\n"));
  EXPECT_TRUE(base::PathExists(outside_.Append("data").Append("keep.txt")));
  EXPECT_TRUE(base::PathExists(context_.manifest));
  EXPECT_TRUE(StillProtected());
}

// A quit-marker override aimed at an owner marker is refused.
TEST_F(MagicanUninstallRunnerTest, AQuitMarkerOverrideCannotReachAMarker) {
  InstallManifest manifest = ContainerManifest();
  manifest.installed_by_us.launch_agent = false;
  manifest.installed_by_us.container_runtime = "none";
  manifest.installed_by_us.homebrew = false;
  WriteManifest(manifest);
  context_.quit_marker =
      support_.Append("run").Append("runtime-lifecycle.owner");
  const std::string summary = Run(kUninstallOnlyTools);
  EXPECT_NE(summary.find(base::StrCat(
                {"REFUSED to remove ", context_.quit_marker.value(),
                 " (Magican never deletes owner markers, locks, sockets or "
                 "app bundles)."})),
            std::string::npos)
      << summary;
  EXPECT_TRUE(StillProtected());
}

}  // namespace
}  // namespace magican::runtime
