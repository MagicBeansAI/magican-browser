// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/uninstall_plan.h"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/strings/string_number_conversions.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/native_service.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

using enum UninstallStep;
using Steps = std::vector<UninstallStep>;

size_t Position(const Steps& plan, UninstallStep step) {
  return static_cast<size_t>(std::ranges::find(plan, step) - plan.begin());
}

// cleanup.rs's services_stop_before_their_data_is_removed.
TEST(MagicanUninstallPlan, ServicesStopBeforeTheirDataIsRemoved) {
  for (const bool native : {false, true}) {
    const Steps plan =
        UninstallPlan(kUninstallToolsAndData, native, true).value();
    EXPECT_EQ(plan,
              (Steps{kStopRemoveContainer, kRemoveImage, kRemoveLaunchAgent,
                     kRemoveInstalledTools, kRemoveQuitMarker, kRemoveDataDirs,
                     kRemoveManifest}));
    EXPECT_LT(Position(plan, kRemoveInstalledTools),
              Position(plan, kRemoveDataDirs));
  }
  EXPECT_EQ(UninstallPlan(kUninstallOnlyTools, true, true).value(),
            (Steps{kStopRemoveContainer, kRemoveImage, kRemoveLaunchAgent,
                   kRemoveInstalledTools, kRemoveQuitMarker}));
  // Data-only cleanup keeps the marker, like scripts/cleanup.sh.
  EXPECT_FALSE(std::ranges::contains(
      UninstallPlan(kUninstallOnlyData, true, true).value(),
      kRemoveQuitMarker));
}

// cleanup.rs's only_data_with_our_native_service_stops_reseeds_and_restarts_it.
TEST(MagicanUninstallPlan, OnlyDataStopsReseedsAndRestartsOurNativeService) {
  EXPECT_EQ(UninstallPlan(kUninstallOnlyData, true, true).value(),
            (Steps{kStopRemoveContainer, kStopNativeService, kRemoveDataDirs,
                   kReseedAndStartNative}));
  // A service that predates Desktop is never touched.
  EXPECT_EQ(UninstallPlan(kUninstallOnlyData, true, false).value(),
            (Steps{kStopRemoveContainer, kWarnForeignNativeService,
                   kRemoveDataDirs}));
  EXPECT_EQ(UninstallPlan(kUninstallOnlyData, false, true).value(),
            (Steps{kStopRemoveContainer, kRemoveDataDirs}));
  EXPECT_EQ(UninstallPlan("everything", true, true).error(),
            "Unknown cleanup mode \"everything\". Expected: tools-and-data, "
            "only-tools, only-data");
}

// commands.rs:1557-1560 and cleanup.rs:59-71: only the two modes that remove
// data folders ask for the typed word and the review.
TEST(MagicanUninstallPlan, OnlyTheDataRemovingModesAskForTheWord) {
  EXPECT_TRUE(UninstallModeRemovesData(kUninstallToolsAndData));
  EXPECT_TRUE(UninstallModeRemovesData(kUninstallOnlyData));
  EXPECT_FALSE(UninstallModeRemovesData(kUninstallOnlyTools));
  EXPECT_FALSE(UninstallModeRemovesData("everything"));
  EXPECT_FALSE(UninstallModeRemovesData(""));
}

// uninstall's arguments (commands.rs:1550-1555, Settings.svelte:1347-1351):
// a known mode, and the review as This Mac sends it for a mode that removes
// data. Unknown modes, any other key and a wrong type are refused.
TEST(MagicanUninstallPlan, ArgumentsAreAModeWithAnOptionalReview) {
  for (const char* mode :
       {kUninstallToolsAndData, kUninstallOnlyTools, kUninstallOnlyData}) {
    const base::Value args(base::DictValue().Set("mode", mode));
    const std::optional<UninstallRequest> request = ParseUninstallArgs(&args);
    ASSERT_TRUE(request);
    EXPECT_EQ(request->mode, mode);
    EXPECT_FALSE(request->confirmation);
    EXPECT_FALSE(request->approved_data_paths);
  }
  const base::Value reviewed(
      base::DictValue()
          .Set("mode", "only-data")
          .Set("confirmation", "DELETE")
          .Set("approvedDataPaths",
               base::ListValue()
                   .Append("/Users/me/MagicianNotes")
                   .Append("/Users/me/Data")));
  const std::optional<UninstallRequest> request = ParseUninstallArgs(&reviewed);
  ASSERT_TRUE(request);
  EXPECT_EQ(request->mode, "only-data");
  EXPECT_EQ(request->confirmation, std::optional<std::string>("DELETE"));
  EXPECT_EQ(request->approved_data_paths,
            std::optional(std::vector<std::string>(
                {"/Users/me/MagicianNotes", "/Users/me/Data"})));
  // An empty review is a review: the recorded folders are already missing
  // (Settings.svelte:2744).
  const base::Value nothing(base::DictValue()
                                .Set("mode", "tools-and-data")
                                .Set("approvedDataPaths", base::ListValue()));
  const std::optional<UninstallRequest> nothing_request =
      ParseUninstallArgs(&nothing);
  ASSERT_TRUE(nothing_request);
  EXPECT_EQ(nothing_request->approved_data_paths,
            std::optional(std::vector<std::string>{}));
  // The word is checked when uninstall runs, not here: only-tools sends
  // the empty one, and a mistyped one is Tauri's own refusal.
  const base::Value mistyped(base::DictValue()
                                 .Set("mode", "only-tools")
                                 .Set("confirmation", ""));
  const std::optional<UninstallRequest> mistyped_request =
      ParseUninstallArgs(&mistyped);
  ASSERT_TRUE(mistyped_request);
  EXPECT_EQ(mistyped_request->confirmation, std::optional<std::string>(""));

  const base::Value unknown(base::DictValue().Set("mode", "everything"));
  const base::Value number(base::DictValue().Set("mode", 1));
  const base::Value extra(
      base::DictValue().Set("mode", "only-data").Set("force", true));
  const base::Value empty(base::Value::Type::DICT);
  const base::Value list(base::Value::Type::LIST);
  const base::Value word_number(base::DictValue()
                                    .Set("mode", "only-data")
                                    .Set("confirmation", 1));
  const base::Value word_too_long(
      base::DictValue()
          .Set("mode", "only-data")
          .Set("confirmation",
               std::string(kMaxConfirmationBytes + 1, 'x')));
  const base::Value paths_not_a_list(
      base::DictValue()
          .Set("mode", "only-data")
          .Set("approvedDataPaths", "/Users/me"));
  const base::Value path_not_a_string(base::DictValue()
                                          .Set("mode", "only-data")
                                          .Set("approvedDataPaths",
                                               base::ListValue().Append(1)));
  const base::Value path_empty(base::DictValue()
                                   .Set("mode", "only-data")
                                   .Set("approvedDataPaths",
                                        base::ListValue().Append("")));
  // A string the browser would never show: it holds a NUL.
  const base::Value path_with_nul(
      base::DictValue()
          .Set("mode", "only-data")
          .Set("approvedDataPaths",
               base::ListValue().Append(std::string(
                   "/Users/me\0x", sizeof("/Users/me\0x") - 1))));
  const base::Value path_too_long(
      base::DictValue()
          .Set("mode", "only-data")
          .Set("approvedDataPaths",
               base::ListValue().Append(
                   std::string(kMaxDataPathBytes + 1, 'x'))));
  base::ListValue too_many;
  for (size_t i = 0; i < kMaxApprovedDataPaths + 1; ++i) {
    too_many.Append("/Users/me/" + base::NumberToString(i));
  }
  const base::Value paths_too_many(
      base::DictValue().Set("mode", "only-data").Set("approvedDataPaths",
                                                     std::move(too_many)));
  for (const base::Value* bad :
       {&unknown, &number, &extra, &empty, &list, &word_number,
        &word_too_long, &paths_not_a_list, &path_not_a_string, &path_empty,
        &path_with_nul, &path_too_long, &paths_too_many}) {
    EXPECT_FALSE(ParseUninstallArgs(bad)) << *bad;
  }
  EXPECT_FALSE(ParseUninstallArgs(nullptr));
}

// cleanup.rs's home_itself_or_an_ancestor_is_never_a_data_folder.
TEST(MagicanUninstallPlan, HomeItselfOrAnAncestorIsNeverADataFolder) {
  const base::FilePath home("/Users/me");
  EXPECT_TRUE(IsStrictlyUnder(base::FilePath("/Users/me/MagicianNotes"), home));
  EXPECT_FALSE(IsStrictlyUnder(base::FilePath("/Users/me"), home));
  EXPECT_FALSE(IsStrictlyUnder(base::FilePath("/Users"), home));
  EXPECT_FALSE(IsStrictlyUnder(base::FilePath("/"), home));
  EXPECT_FALSE(IsStrictlyUnder(base::FilePath("/Users/meme"), home));
  EXPECT_FALSE(
      IsStrictlyUnder(base::FilePath("/Users/me/x"), base::FilePath()));
}

// cleanup.rs's the_service_root_is_reseeded_only_when_it_was_actually_removed.
TEST(MagicanUninstallPlan, TheServiceRootIsReseededOnlyWhenRemoved) {
  const std::vector<base::FilePath> removed = {
      base::FilePath("/Volumes/ssd/MagicianNotes")};
  EXPECT_TRUE(RootWasRemoved(base::FilePath("/Volumes/ssd/MagicianNotes"),
                             std::nullopt, removed));
  EXPECT_TRUE(RootWasRemoved(base::FilePath("/Volumes/ssd/MagicianNotes/sub"),
                             std::nullopt, removed));
  // A symlinked root matches through its canonical target.
  EXPECT_TRUE(RootWasRemoved(base::FilePath("/Users/me/MagicianNotes"),
                             base::FilePath("/Volumes/ssd/MagicianNotes"),
                             removed));
  EXPECT_FALSE(RootWasRemoved(base::FilePath("/Users/me/MagicianNotesOld"),
                              std::nullopt, removed));
  // A refused or failed delete never leads to seeding.
  EXPECT_FALSE(RootWasRemoved(base::FilePath("/Volumes/ssd/MagicianNotes"),
                              std::nullopt, {}));
}

// config.rs's the_quit_marker_is_the_env_path_else_the_support_dir_file.
TEST(MagicanUninstallPlan, QuitMarkerIsTheEnvPathElseTheSupportDirFile) {
  const base::FilePath support(
      "/Users/a/Library/Application Support/dev.magician.desktop");
  EXPECT_EQ(DesktopQuitMarkerPath(std::nullopt, support),
            support.Append("desktop-app.quit"));
  EXPECT_EQ(DesktopQuitMarkerPath("  ", support),
            support.Append("desktop-app.quit"));
  EXPECT_EQ(DesktopQuitMarkerPath("/tmp/quit", support),
            base::FilePath("/tmp/quit"));
  EXPECT_EQ(LegacyLaunchAgentPlistPath(base::FilePath("/Users/a")),
            base::FilePath(
                "/Users/a/Library/LaunchAgents/dev.magician.desktop.plist"));
}

// native_runtime.rs's
// the_registered_runtime_root_is_read_back_from_each_service_format.
TEST(MagicanUninstallPlan, RegisteredRootIsReadBackFromThePlist) {
  const base::FilePath root("/Users/Test Person/Magician & \"Notes\"");
  EXPECT_EQ(RuntimeRootFromPlist(RenderMacosService(
                base::FilePath("/Users/Test Person/.magician"), root, {},
                "/usr/bin:/bin")),
            root);
  EXPECT_EQ(RuntimeRootFromPlist("<dict>\n\t\t<key>MAGICIAN_ROOT_DIR</key>\n"
                                 "\t\t<string>/data/notes</string>\n</dict>"),
            base::FilePath("/data/notes"));
  EXPECT_EQ(RuntimeRootFromPlist("<plist></plist>"), std::nullopt);
  EXPECT_EQ(
      RuntimeRootFromPlist("<key>MAGICIAN_ROOT_DIR</key><string></string>"),
      std::nullopt);
}

// A home folder on disk with the support folder's run/ and app-owners/,
// a data folder and a folder outside home. Paths are canonical (/var is a
// symlink on macOS).
class MagicanUninstallPathsTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(home_dir_.CreateUniqueTempDir());
    ASSERT_TRUE(outside_dir_.CreateUniqueTempDir());
    home_ = base::MakeAbsoluteFilePath(home_dir_.GetPath());
    outside_ = base::MakeAbsoluteFilePath(outside_dir_.GetPath());
    ASSERT_FALSE(home_.empty());
    ASSERT_FALSE(outside_.empty());
    support_ = home_.Append("Library")
                   .Append("Application Support")
                   .Append("dev.magician.desktop");
    ASSERT_TRUE(base::CreateDirectory(support_.Append("run")));
    ASSERT_TRUE(base::CreateDirectory(support_.Append("app-owners")));
    Write(support_.Append("run").Append("runtime-lifecycle.owner"), "browser");
    Write(support_.Append("run").Append("settings.sock"), "");
    Write(support_.Append("app-owners").Append("active-owner"), "browser");
    bundle_ = home_.Append("Applications").Append("Magican.app");
    ASSERT_TRUE(base::CreateDirectory(bundle_.Append("Contents")));
    run_ = home_.Append("runtime override");
    ASSERT_TRUE(base::CreateDirectory(run_));
    roots_ = UninstallRootsFor(home_, support_, bundle_, run_);
  }

  void Write(const base::FilePath& path, std::string_view contents) {
    ASSERT_TRUE(base::CreateDirectory(path.DirName()));
    ASSERT_TRUE(base::WriteFile(path, contents));
  }

  base::ScopedTempDir home_dir_;
  base::ScopedTempDir outside_dir_;
  base::FilePath home_;
  base::FilePath outside_;
  base::FilePath support_;
  base::FilePath bundle_;
  base::FilePath run_;
  UninstallRoots roots_;
};

TEST_F(MagicanUninstallPathsTest, RootsAreTheHomeAndTheNeverDeletedPaths) {
  EXPECT_EQ(roots_.home, home_);
  for (const base::FilePath& kept :
       {support_.Append("run"), support_.Append("app-owners"), bundle_, run_}) {
    EXPECT_TRUE(std::ranges::contains(roots_.protected_paths, kept)) << kept;
  }
}

// A data folder goes, except its run/ folder of owner markers, every app
// bundle in it, and what its symlinks point to.
TEST_F(MagicanUninstallPathsTest, ADataFolderKeepsRunBundlesAndLinkTargets) {
  const base::FilePath notes = home_.Append("MagicianNotes");
  Write(notes.Append("magician-config.yaml"), "config");
  Write(notes.Append("logs").Append("deep").Append("a.log"), "log");
  Write(notes.Append("run").Append("host-gateway.owner"), "browser");
  Write(notes.Append("run").Append("edge-client.lock"), "");
  Write(notes.Append("tools").Append("Helper.app").Append("Info.plist"), "x");
  Write(notes.Append("tools").Append("other.txt"), "x");
  Write(outside_.Append("precious.txt"), "keep");
  ASSERT_TRUE(
      base::CreateSymbolicLink(outside_, notes.Append("logs").Append("out")));
  ASSERT_TRUE(base::CreateSymbolicLink(outside_.Append("precious.txt"),
                                       notes.Append("file-link")));

  const auto target = ResolveDataDir(notes.value(), roots_);
  ASSERT_TRUE(target.has_value());
  EXPECT_EQ(target->kind, DeletionKind::kTree);
  EXPECT_EQ(target->path, notes);
  const DeletionResult result = Delete(*target, roots_);
  EXPECT_TRUE(result.ok) << result.error;
  EXPECT_EQ(result.kept, 2);

  EXPECT_FALSE(base::PathExists(notes.Append("magician-config.yaml")));
  EXPECT_FALSE(base::PathExists(notes.Append("logs")));
  EXPECT_FALSE(base::PathExists(notes.Append("file-link")));
  EXPECT_FALSE(base::PathExists(notes.Append("tools").Append("other.txt")));
  EXPECT_TRUE(
      base::PathExists(notes.Append("run").Append("host-gateway.owner")));
  EXPECT_TRUE(base::PathExists(notes.Append("run").Append("edge-client.lock")));
  EXPECT_TRUE(base::PathExists(
      notes.Append("tools").Append("Helper.app").Append("Info.plist")));
  // Symlinks were unlinked, never followed.
  EXPECT_TRUE(base::PathExists(outside_.Append("precious.txt")));
}

// X1 r2 I5: a runtime root's run/ is kept wherever a tree meets it, not
// only directly under the tree's top.
TEST_F(MagicanUninstallPathsTest, ATreeKeepsANestedRuntimeRootsRun) {
  const base::FilePath data = home_.Append("Data");
  const base::FilePath root = data.Append("a").Append("b").Append("root");
  const base::FilePath second = data.Append("second");
  Write(root.Append("run").Append("host-gateway.owner"), "browser");
  Write(root.Append("run").Append("browser.sock"), "");
  Write(root.Append("magician-config.yaml"), "config");
  Write(second.Append("run").Append("edge-client.owner"), "browser");
  Write(data.Append("a").Append("note.txt"), "x");
  // A folder that only looks like a runtime's run/ is no root's.
  Write(data.Append("c").Append("run").Append("cache.bin"), "x");
  ProtectRuntimeRoot(root, &roots_);
  ProtectRuntimeRoot(second, &roots_);

  const auto target = ResolveDataDir(data.value(), roots_);
  ASSERT_TRUE(target.has_value());
  EXPECT_EQ(target->kind, DeletionKind::kTree);
  const DeletionResult result = Delete(*target, roots_);
  EXPECT_TRUE(result.ok) << result.error;
  EXPECT_EQ(result.kept, 2);
  EXPECT_TRUE(
      base::PathExists(root.Append("run").Append("host-gateway.owner")));
  EXPECT_TRUE(base::PathExists(root.Append("run").Append("browser.sock")));
  EXPECT_TRUE(
      base::PathExists(second.Append("run").Append("edge-client.owner")));
  EXPECT_FALSE(base::PathExists(root.Append("magician-config.yaml")));
  EXPECT_FALSE(base::PathExists(data.Append("a").Append("note.txt")));
  EXPECT_FALSE(base::PathExists(data.Append("c")));

  // Without the root, the nested run/ would have gone.
  const base::FilePath unprotected = home_.Append("Other");
  Write(unprotected.Append("x").Append("root").Append("run").Append("a.lock"),
        "");
  const auto other = ResolveDataDir(unprotected.value(), roots_);
  ASSERT_TRUE(other.has_value());
  EXPECT_TRUE(Delete(*other, roots_).ok);
  EXPECT_FALSE(base::PathExists(unprotected));
}

// Self x1r2 m2: a symlink on the path to a runtime root inside a deleted
// tree stays, so the root's real run/ is still found at the root's path.
TEST_F(MagicanUninstallPathsTest, ASymlinkOnARuntimeRootsPathIsKept) {
  const base::FilePath data = home_.Append("Data");
  // A parent of the root is a link out of the tree.
  const base::FilePath elsewhere = outside_.Append("elsewhere");
  Write(elsewhere.Append("root").Append("run").Append("host-gateway.owner"),
        "browser");
  ASSERT_TRUE(base::CreateDirectory(data));
  ASSERT_TRUE(base::CreateSymbolicLink(elsewhere, data.Append("link")));
  const base::FilePath via_link = data.Append("link").Append("root");
  // The root itself is a link out of the tree.
  const base::FilePath real_root = outside_.Append("real-root");
  Write(real_root.Append("run").Append("edge-client.owner"), "browser");
  ASSERT_TRUE(base::CreateSymbolicLink(real_root, data.Append("root")));
  // A link to a folder inside the tree.
  Write(data.Append("real").Append("root").Append("run").Append("a.lock"), "");
  Write(data.Append("real").Append("root").Append("config.yaml"), "config");
  ASSERT_TRUE(
      base::CreateSymbolicLink(data.Append("real"), data.Append("inner")));
  // A link on no root's path.
  ASSERT_TRUE(base::CreateSymbolicLink(outside_, data.Append("stray")));
  Write(data.Append("note.txt"), "x");
  ProtectRuntimeRoot(via_link, &roots_);
  ProtectRuntimeRoot(data.Append("root"), &roots_);
  ProtectRuntimeRoot(data.Append("inner").Append("root"), &roots_);

  const auto target = ResolveDataDir(data.value(), roots_);
  ASSERT_TRUE(target.has_value());
  EXPECT_EQ(target->kind, DeletionKind::kTree);
  const DeletionResult result = Delete(*target, roots_);
  EXPECT_TRUE(result.ok) << result.error;
  // The three links and the inner root's run/.
  EXPECT_EQ(result.kept, 4);
  EXPECT_TRUE(base::IsLink(data.Append("link")));
  EXPECT_TRUE(base::IsLink(data.Append("root")));
  EXPECT_TRUE(base::IsLink(data.Append("inner")));
  EXPECT_TRUE(
      base::PathExists(via_link.Append("run").Append("host-gateway.owner")));
  EXPECT_TRUE(base::PathExists(
      data.Append("root").Append("run").Append("edge-client.owner")));
  EXPECT_TRUE(base::PathExists(
      data.Append("inner").Append("root").Append("run").Append("a.lock")));
  EXPECT_FALSE(base::PathExists(
      data.Append("real").Append("root").Append("config.yaml")));
  EXPECT_FALSE(base::IsLink(data.Append("stray")));
  EXPECT_FALSE(base::PathExists(data.Append("note.txt")));
  EXPECT_TRUE(base::DirectoryExists(outside_));
}

// X3 I5: a second link met only inside the first one's target stays too.
// The root is Data/a/root, with Data/a -> b (relative) and
// Data/b -> Data/real (absolute); neither the given nor the canonical
// spelling names b.
TEST_F(MagicanUninstallPathsTest, EveryHopOfALinkChainToARootIsKept) {
  const base::FilePath data = home_.Append("Data");
  const base::FilePath real_root = data.Append("real").Append("root");
  Write(real_root.Append("run").Append("host-gateway.owner"), "browser");
  Write(real_root.Append("config.yaml"), "config");
  Write(data.Append("note.txt"), "x");
  ASSERT_TRUE(base::CreateSymbolicLink(data.Append("real"), data.Append("b")));
  ASSERT_TRUE(base::CreateSymbolicLink(base::FilePath("b"), data.Append("a")));
  // A chain on no root's path goes.
  ASSERT_TRUE(base::CreateSymbolicLink(base::FilePath("d"), data.Append("c")));
  ASSERT_TRUE(base::CreateSymbolicLink(outside_, data.Append("d")));
  const base::FilePath root = data.Append("a").Append("root");
  ProtectRuntimeRoot(root, &roots_);

  const auto target = ResolveDataDir(data.value(), roots_);
  ASSERT_TRUE(target.has_value());
  const DeletionResult result = Delete(*target, roots_);
  EXPECT_TRUE(result.ok) << result.error;
  // a, b and real/root/run.
  EXPECT_EQ(result.kept, 3);
  EXPECT_TRUE(base::IsLink(data.Append("a")));
  EXPECT_TRUE(base::IsLink(data.Append("b")));
  EXPECT_TRUE(
      base::PathExists(root.Append("run").Append("host-gateway.owner")));
  EXPECT_FALSE(base::PathExists(real_root.Append("config.yaml")));
  EXPECT_FALSE(base::IsLink(data.Append("c")));
  EXPECT_FALSE(base::IsLink(data.Append("d")));
  EXPECT_FALSE(base::PathExists(data.Append("note.txt")));
  EXPECT_TRUE(base::DirectoryExists(outside_));
}

// X3 I5: a route that cannot be followed to its end (here a loop) could
// pass through any folder, so no tree is cleaned.
TEST_F(MagicanUninstallPathsTest, AnUnfollowableRouteToARootCleansNothing) {
  const base::FilePath data = home_.Append("Data");
  Write(data.Append("note.txt"), "x");
  ASSERT_TRUE(base::CreateSymbolicLink(data.Append("y"), data.Append("x")));
  ASSERT_TRUE(base::CreateSymbolicLink(data.Append("x"), data.Append("y")));
  ProtectRuntimeRoot(data.Append("x").Append("root"), &roots_);

  const auto target = ResolveDataDir(data.value(), roots_);
  ASSERT_TRUE(target.has_value());
  const DeletionResult result = Delete(*target, roots_);
  EXPECT_FALSE(result.ok);
  EXPECT_EQ(result.error,
            "the path to a runtime folder's run/ has symbolic links that "
            "cannot be followed to the end, so no folder is cleaned");
  EXPECT_TRUE(base::PathExists(data.Append("note.txt")));
  EXPECT_TRUE(base::IsLink(data.Append("x")));
  EXPECT_TRUE(base::IsLink(data.Append("y")));
}

// C1 15:30: a recorded data folder that is a link on a runtime root's
// route is refused, never unlinked: the root itself, a parent of it, and
// each hop of a two-hop chain (Data/a -> b relative, Data/b -> Data/real
// absolute, root Data/a/root; b is met only inside a's target). Every run/
// stays reachable at its root's path. A link on no route keeps the link
// rule.
TEST_F(MagicanUninstallPathsTest, ALinkOnARuntimeRootsRouteIsRefused) {
  const base::FilePath data = home_.Append("Data");
  // The root itself is a link.
  const base::FilePath real_root = outside_.Append("real-root");
  Write(real_root.Append("run").Append("edge-client.owner"), "browser");
  ASSERT_TRUE(base::CreateDirectory(data));
  ASSERT_TRUE(base::CreateSymbolicLink(real_root, data.Append("root")));
  ProtectRuntimeRoot(data.Append("root"), &roots_);
  // A parent of the root is a link.
  const base::FilePath elsewhere = outside_.Append("elsewhere");
  Write(elsewhere.Append("root").Append("run").Append("host-gateway.owner"),
        "browser");
  ASSERT_TRUE(base::CreateSymbolicLink(elsewhere, data.Append("parent")));
  ProtectRuntimeRoot(data.Append("parent").Append("root"), &roots_);
  // A two-hop chain.
  Write(data.Append("real").Append("root").Append("run").Append("a.lock"), "");
  ASSERT_TRUE(base::CreateSymbolicLink(data.Append("real"), data.Append("b")));
  ASSERT_TRUE(base::CreateSymbolicLink(base::FilePath("b"), data.Append("a")));
  ProtectRuntimeRoot(data.Append("a").Append("root"), &roots_);
  // A link on no root's route.
  ASSERT_TRUE(base::CreateSymbolicLink(outside_, data.Append("stray")));

  const std::vector<base::FilePath> on_route = {
      data.Append("root"), data.Append("parent"), data.Append("a"),
      data.Append("b")};
  for (const base::FilePath& link : on_route) {
    for (const std::string& text : {link.value(), link.value() + "/"}) {
      EXPECT_EQ(ResolveDataDir(text, roots_).error(),
                DeletionRefusal::kLinkOnRuntimeRoute)
          << text;
    }
    EXPECT_TRUE(base::IsLink(link)) << link;
  }
  EXPECT_EQ(DeletionRefusalReason(DeletionRefusal::kLinkOnRuntimeRoute),
            "(it is a symbolic link on the path to a runtime folder)");
  EXPECT_TRUE(base::PathExists(
      data.Append("root").Append("run").Append("edge-client.owner")));
  EXPECT_TRUE(base::PathExists(
      data.Append("parent").Append("root").Append("run").Append(
          "host-gateway.owner")));
  EXPECT_TRUE(base::PathExists(
      data.Append("a").Append("root").Append("run").Append("a.lock")));

  const auto stray = ResolveDataDir(data.Append("stray").value(), roots_);
  ASSERT_TRUE(stray.has_value());
  EXPECT_EQ(stray->kind, DeletionKind::kLink);
  EXPECT_TRUE(Delete(*stray, roots_).ok);
  EXPECT_FALSE(base::IsLink(data.Append("stray")));
  EXPECT_TRUE(base::DirectoryExists(outside_));
}

// C1 15:30, fail closed: while a route to a root cannot be followed to its
// end, it could pass through any link, so no symlinked data folder is
// unlinked.
TEST_F(MagicanUninstallPathsTest, NoLinkIsUnlinkedWhileARouteIsUnfollowable) {
  const base::FilePath data = home_.Append("Data");
  ASSERT_TRUE(base::CreateDirectory(data));
  ASSERT_TRUE(base::CreateSymbolicLink(data.Append("y"), data.Append("x")));
  ASSERT_TRUE(base::CreateSymbolicLink(data.Append("x"), data.Append("y")));
  ProtectRuntimeRoot(data.Append("x").Append("root"), &roots_);
  Write(outside_.Append("real").Append("keep.txt"), "keep");
  const base::FilePath link = home_.Append("Notes");
  ASSERT_TRUE(base::CreateSymbolicLink(outside_.Append("real"), link));

  EXPECT_EQ(ResolveDataDir(link.value(), roots_).error(),
            DeletionRefusal::kLinkOnRuntimeRoute);
  EXPECT_TRUE(base::IsLink(link));
}

// Self c1-1530 r1 m4: a linked data folder is unlinked only while the entry
// is the link that was checked. A link swapped in after the check, or a
// parent folder swapped for another, is left in place, and that step fails
// with the fixed error.
TEST_F(MagicanUninstallPathsTest, ALinkIsUnlinkedOnlyWhileItIsTheOneChecked) {
  Write(outside_.Append("first").Append("keep.txt"), "keep");
  Write(outside_.Append("second").Append("keep.txt"), "keep");
  const base::FilePath link = home_.Append("Notes");
  ASSERT_TRUE(base::CreateSymbolicLink(outside_.Append("first"), link));
  const auto target = ResolveDataDir(link.value(), roots_);
  ASSERT_TRUE(target.has_value());
  EXPECT_EQ(target->kind, DeletionKind::kLink);
  EXPECT_TRUE(target->unlink_only_if_unchanged);
  // Another link renamed over it after the check: both existed at once, so
  // the identities differ.
  const base::FilePath swapped_in = home_.Append("Notes.new");
  ASSERT_TRUE(base::CreateSymbolicLink(outside_.Append("second"), swapped_in));
  ASSERT_TRUE(base::Move(swapped_in, link));
  const DeletionResult swapped = Delete(*target, roots_);
  EXPECT_FALSE(swapped.ok);
  EXPECT_EQ(swapped.error, kLinkChangedError);
  EXPECT_TRUE(base::IsLink(link));
  // Checked again, the new link goes, and its target stays.
  const auto again = ResolveDataDir(link.value(), roots_);
  ASSERT_TRUE(again.has_value());
  EXPECT_TRUE(Delete(*again, roots_).ok);
  EXPECT_FALSE(base::IsLink(link));
  EXPECT_TRUE(base::PathExists(outside_.Append("second").Append("keep.txt")));

  // The parent folder swapped for another holding a link of the same name.
  const base::FilePath parent = home_.Append("Parent");
  ASSERT_TRUE(base::CreateDirectory(parent));
  ASSERT_TRUE(base::CreateSymbolicLink(outside_.Append("first"),
                                       parent.Append("data")));
  const auto in_parent = ResolveDataDir(parent.Append("data").value(), roots_);
  ASSERT_TRUE(in_parent.has_value());
  const base::FilePath other = home_.Append("Other");
  ASSERT_TRUE(base::CreateDirectory(other));
  ASSERT_TRUE(
      base::CreateSymbolicLink(outside_.Append("first"), other.Append("data")));
  ASSERT_TRUE(base::Move(parent, home_.Append("Parent.old")));
  ASSERT_TRUE(base::Move(other, parent));
  const DeletionResult moved = Delete(*in_parent, roots_);
  EXPECT_FALSE(moved.ok);
  EXPECT_EQ(moved.error, kLinkChangedError);
  EXPECT_TRUE(base::IsLink(parent.Append("data")));
  EXPECT_TRUE(base::IsLink(home_.Append("Parent.old").Append("data")));
  EXPECT_TRUE(base::PathExists(outside_.Append("first").Append("keep.txt")));
}

// X1 r2 I5: a runtime root's run/, or anything inside it at any depth, is
// never a target, while a folder holding it may be.
TEST_F(MagicanUninstallPathsTest, ARuntimeRootsRunIsNeverATarget) {
  const base::FilePath root = home_.Append("Roots").Append("root");
  const base::FilePath deep =
      root.Append("run").Append("sessions").Append("one");
  Write(deep.Append("socket"), "");
  ProtectRuntimeRoot(root, &roots_);
  for (const base::FilePath& dir :
       {root.Append("run"), root.Append("run").Append("sessions"), deep}) {
    EXPECT_EQ(ResolveDataDir(dir.value(), roots_).error(),
              DeletionRefusal::kNeverDeleted)
        << dir;
  }
  EXPECT_EQ(ResolveFile(deep.Append("socket"), roots_).error(),
            DeletionRefusal::kNeverDeleted);
  EXPECT_TRUE(ResolveDataDir(root.value(), roots_).has_value());
  EXPECT_TRUE(ResolveDataDir(root.DirName().value(), roots_).has_value());
}

// The run/ of a root reached through a symlinked parent is protected in
// both spellings.
TEST_F(MagicanUninstallPathsTest, ARuntimeRootIsProtectedAsGivenAndResolved) {
  const base::FilePath real = home_.Append("Real");
  ASSERT_TRUE(base::CreateDirectory(real.Append("root")));
  ASSERT_TRUE(base::CreateSymbolicLink(real, home_.Append("Via")));
  ProtectRuntimeRoot(home_.Append("Via").Append("root"), &roots_);
  EXPECT_TRUE(
      std::ranges::contains(roots_.runtime_run_dirs,
                            home_.Append("Via").Append("root").Append("run")));
  EXPECT_TRUE(std::ranges::contains(roots_.runtime_run_dirs,
                                    real.Append("root").Append("run")));
  // Relative or empty roots add nothing.
  const size_t count = roots_.runtime_run_dirs.size();
  ProtectRuntimeRoot(base::FilePath("relative"), &roots_);
  ProtectRuntimeRoot(base::FilePath(), &roots_);
  EXPECT_EQ(roots_.runtime_run_dirs.size(), count);
}

TEST_F(MagicanUninstallPathsTest, AnEmptiedDataFolderGoesEntirely) {
  const base::FilePath notes = home_.Append("Notes");
  Write(notes.Append("a").Append("b").Append("c.txt"), "x");
  const auto target = ResolveDataDir(notes.value(), roots_);
  ASSERT_TRUE(target.has_value());
  const DeletionResult result = Delete(*target, roots_);
  EXPECT_TRUE(result.ok) << result.error;
  EXPECT_EQ(result.kept, 0);
  EXPECT_FALSE(base::PathExists(notes));
}

TEST_F(MagicanUninstallPathsTest, ADataFolderMustBeStrictlyUnderHome) {
  Write(outside_.Append("data").Append("keep.txt"), "keep");
  EXPECT_EQ(ResolveDataDir(outside_.Append("data").value(), roots_).error(),
            DeletionRefusal::kOutsideRoots);
  EXPECT_EQ(ResolveDataDir(home_.value(), roots_).error(),
            DeletionRefusal::kOutsideRoots);
  EXPECT_EQ(ResolveDataDir(home_.DirName().value(), roots_).error(),
            DeletionRefusal::kOutsideRoots);
  EXPECT_EQ(ResolveDataDir("/", roots_).error(),
            DeletionRefusal::kOutsideRoots);
  // An intermediate symlink that leads out of home is refused too.
  ASSERT_TRUE(base::CreateSymbolicLink(outside_, home_.Append("via")));
  EXPECT_EQ(ResolveDataDir(home_.Append("via").Append("data").value(), roots_)
                .error(),
            DeletionRefusal::kOutsideRoots);
  EXPECT_TRUE(base::PathExists(outside_.Append("data").Append("keep.txt")));
}

TEST_F(MagicanUninstallPathsTest, DotDotIsRefusedAndMissingIsSkipped) {
  ASSERT_TRUE(base::CreateDirectory(home_.Append("Notes")));
  EXPECT_EQ(
      ResolveDataDir(home_.Append("Notes").Append("..").Append("Notes").value(),
                     roots_)
          .error(),
      DeletionRefusal::kDotDot);
  EXPECT_EQ(ResolveDataDir(home_.Append("Missing").value(), roots_).error(),
            DeletionRefusal::kNothingThere);
  // Tauri's manifest test value: canonicalize never expands "~".
  EXPECT_EQ(ResolveDataDir("~/magician_data_v3", roots_).error(),
            DeletionRefusal::kNothingThere);
  EXPECT_EQ(ResolveDataDir("", roots_).error(), DeletionRefusal::kNothingThere);
}

// Self s5 r1 I1: lstat follows a final symlink when the path ends in "/" or
// "/.". "<link>/" is still the link, never a tree of its target, and a "."
// component is refused, so the target survives either way.
TEST_F(MagicanUninstallPathsTest, ATrailingSlashOrDotNeverReachesALinksTarget) {
  Write(home_.Append("Real").Append("keep.txt"), "keep");
  const base::FilePath link = home_.Append("Notes");
  ASSERT_TRUE(base::CreateSymbolicLink(home_.Append("Real"), link));
  for (const std::string& text : {link.value() + "/", link.value() + "//"}) {
    const auto target = ResolveDataDir(text, roots_);
    ASSERT_TRUE(target.has_value()) << text;
    EXPECT_EQ(target->kind, DeletionKind::kLink) << text;
    EXPECT_EQ(target->path, link) << text;
  }
  for (const std::string& text :
       {link.Append(".").value(), link.value() + "/./",
        home_.Append(".").Append("Notes").value()}) {
    EXPECT_EQ(ResolveDataDir(text, roots_).error(),
              DeletionRefusal::kOutsideRoots)
        << text;
  }
  const auto target = ResolveDataDir(link.value() + "/", roots_);
  ASSERT_TRUE(target.has_value());
  EXPECT_TRUE(Delete(*target, roots_).ok);
  EXPECT_FALSE(base::IsLink(link));
  EXPECT_TRUE(base::PathExists(home_.Append("Real").Append("keep.txt")));
}

// Self s5 r1 I1, for the install prefix and the fixed files.
TEST_F(MagicanUninstallPathsTest, ATrailingSlashKeepsAPrefixOrFileALink) {
  Write(outside_.Append("pkg").Append("MANIFEST.yaml"), "version: 1");
  const base::FilePath prefix = home_.Append(".magician");
  ASSERT_TRUE(base::CreateSymbolicLink(outside_.Append("pkg"), prefix));
  const auto link =
      ResolveInstallPrefix(base::FilePath(prefix.value() + "/"), roots_);
  ASSERT_TRUE(link.has_value());
  EXPECT_EQ(link->kind, DeletionKind::kLink);
  EXPECT_EQ(link->path, prefix);
  EXPECT_EQ(ResolveInstallPrefix(prefix.Append("."), roots_).error(),
            DeletionRefusal::kOutsideRoots);
  EXPECT_TRUE(Delete(*link, roots_).ok);
  EXPECT_FALSE(base::IsLink(prefix));
  EXPECT_TRUE(base::PathExists(outside_.Append("pkg").Append("MANIFEST.yaml")));

  Write(outside_.Append("plist"), "keep");
  const base::FilePath plist = home_.Append("Library")
                                   .Append("LaunchAgents")
                                   .Append("dev.magician.desktop.plist");
  ASSERT_TRUE(base::CreateDirectory(plist.DirName()));
  ASSERT_TRUE(base::CreateSymbolicLink(outside_.Append("plist"), plist));
  const auto file = ResolveFile(base::FilePath(plist.value() + "/"), roots_);
  ASSERT_TRUE(file.has_value());
  EXPECT_EQ(file->kind, DeletionKind::kLink);
  EXPECT_EQ(file->path, plist);
}

// The brief's rule: the link goes, never its target, inside home or out.
TEST_F(MagicanUninstallPathsTest, ASymlinkedDataFolderLosesOnlyTheLink) {
  Write(outside_.Append("real").Append("keep.txt"), "keep");
  Write(home_.Append("Real").Append("keep.txt"), "keep");
  const base::FilePath out_link = home_.Append("NotesOut");
  const base::FilePath in_link = home_.Append("NotesIn");
  ASSERT_TRUE(base::CreateSymbolicLink(outside_.Append("real"), out_link));
  ASSERT_TRUE(base::CreateSymbolicLink(home_.Append("Real"), in_link));
  for (const base::FilePath& link : {out_link, in_link}) {
    const auto target = ResolveDataDir(link.value(), roots_);
    ASSERT_TRUE(target.has_value()) << link;
    EXPECT_EQ(target->kind, DeletionKind::kLink);
    EXPECT_EQ(target->path, link);
    EXPECT_TRUE(Delete(*target, roots_).ok);
    EXPECT_FALSE(base::IsLink(link));
  }
  EXPECT_TRUE(base::PathExists(outside_.Append("real").Append("keep.txt")));
  EXPECT_TRUE(base::PathExists(home_.Append("Real").Append("keep.txt")));
  // A dangling link does not resolve, so Tauri skips it quietly.
  const base::FilePath dangling = home_.Append("Dangling");
  ASSERT_TRUE(base::CreateSymbolicLink(home_.Append("gone"), dangling));
  EXPECT_EQ(ResolveDataDir(dangling.value(), roots_).error(),
            DeletionRefusal::kNothingThere);
  EXPECT_TRUE(base::IsLink(dangling));
}

TEST_F(MagicanUninstallPathsTest, NeverDeletedPathsAreRefused) {
  const base::FilePath holds_run = home_.Append("Data");
  ASSERT_TRUE(base::CreateDirectory(holds_run.Append("run")));
  for (const base::FilePath& dir : {
           // Holds <support>/run and <support>/app-owners.
           support_,
           home_.Append("Library"),
           support_.Append("run"),
           support_.Append("app-owners"),
           // The browser's bundle, inside it, or a folder that holds it.
           bundle_,
           bundle_.Append("Contents"),
           home_.Append("Applications"),
           // A run/ folder, wherever it is.
           holds_run.Append("run"),
       }) {
    ASSERT_TRUE(base::PathExists(dir)) << dir;
    EXPECT_EQ(ResolveDataDir(dir.value(), roots_).error(),
              DeletionRefusal::kNeverDeleted)
        << dir;
  }
  // Any app bundle, not only the browser's.
  ASSERT_TRUE(base::CreateDirectory(home_.Append("Other.APP")));
  EXPECT_EQ(ResolveDataDir(home_.Append("Other.APP").value(), roots_).error(),
            DeletionRefusal::kNeverDeleted);
  EXPECT_TRUE(base::PathExists(
      support_.Append("run").Append("runtime-lifecycle.owner")));
  EXPECT_TRUE(base::PathExists(support_.Append("run").Append("settings.sock")));
}

// Self s5 r1 m1: a case alias of a protected run/ folder, or of a runtime
// root's, is refused too, by name, path or file identity, and a tree that
// reaches one keeps it. Only a case-insensitive volume has such aliases.
TEST_F(MagicanUninstallPathsTest, ACaseAliasOfARunFolderStaysProtected) {
  if (!base::PathExists(support_.Append("RUN"))) {
    GTEST_SKIP() << "the volume is case-sensitive";
  }
  EXPECT_EQ(ResolveFile(support_.Append("RUN").Append("settings.sock"), roots_)
                .error(),
            DeletionRefusal::kNeverDeleted);
  EXPECT_EQ(ResolveDataDir(support_.Append("Run").value(), roots_).error(),
            DeletionRefusal::kNeverDeleted);

  const base::FilePath root = home_.Append("Root");
  const base::FilePath socket =
      root.Append("run").Append("sessions").Append("one").Append("socket");
  Write(socket, "");
  ProtectRuntimeRoot(root, &roots_);
  const base::FilePath alias = home_.Append("ROOT").Append("RUN");
  EXPECT_EQ(
      ResolveDataDir(alias.Append("Sessions").Append("one").value(), roots_)
          .error(),
      DeletionRefusal::kNeverDeleted);
  EXPECT_EQ(ResolveFile(alias.Append("sessions").Append("one").Append("socket"),
                        roots_)
                .error(),
            DeletionRefusal::kNeverDeleted);
  const auto target = ResolveDataDir(home_.Append("ROOT").value(), roots_);
  ASSERT_TRUE(target.has_value());
  const DeletionResult result = Delete(*target, roots_);
  EXPECT_TRUE(result.ok) << result.error;
  EXPECT_EQ(result.kept, 1);
  EXPECT_TRUE(base::PathExists(socket));
}

TEST_F(MagicanUninstallPathsTest, FilesMustBeUnderHomeAndNotProtected) {
  const base::FilePath marker = support_.Append("desktop-app.quit");
  Write(marker, "quit-from=tray-menu");
  const auto target = ResolveFile(marker, roots_);
  ASSERT_TRUE(target.has_value());
  EXPECT_EQ(target->kind, DeletionKind::kFile);
  EXPECT_TRUE(Delete(*target, roots_).ok);
  EXPECT_FALSE(base::PathExists(marker));

  // A quit-marker override pointing at an owner marker or settings.sock.
  for (const base::FilePath& kept :
       {support_.Append("run").Append("runtime-lifecycle.owner"),
        support_.Append("run").Append("settings.sock"),
        support_.Append("app-owners").Append("active-owner")}) {
    EXPECT_EQ(ResolveFile(kept, roots_).error(), DeletionRefusal::kNeverDeleted)
        << kept;
    EXPECT_TRUE(base::PathExists(kept));
  }
  Write(outside_.Append("quit"), "x");
  EXPECT_EQ(ResolveFile(outside_.Append("quit"), roots_).error(),
            DeletionRefusal::kOutsideRoots);
  EXPECT_EQ(ResolveFile(base::FilePath("quit"), roots_).error(),
            DeletionRefusal::kOutsideRoots);
  EXPECT_EQ(ResolveFile(support_.Append("..").Append("x.quit"), roots_).error(),
            DeletionRefusal::kOutsideRoots);
  EXPECT_EQ(ResolveFile(support_.Append("missing"), roots_).error(),
            DeletionRefusal::kNothingThere);
  EXPECT_TRUE(base::PathExists(outside_.Append("quit")));
}

TEST_F(MagicanUninstallPathsTest, ASymlinkedFileLosesOnlyTheLink) {
  Write(outside_.Append("plist"), "keep");
  const base::FilePath link = home_.Append("Library")
                                  .Append("LaunchAgents")
                                  .Append("dev.magician.desktop.plist");
  ASSERT_TRUE(base::CreateDirectory(link.DirName()));
  ASSERT_TRUE(base::CreateSymbolicLink(outside_.Append("plist"), link));
  const auto target = ResolveFile(link, roots_);
  ASSERT_TRUE(target.has_value());
  EXPECT_EQ(target->kind, DeletionKind::kLink);
  EXPECT_TRUE(Delete(*target, roots_).ok);
  EXPECT_FALSE(base::IsLink(link));
  EXPECT_TRUE(base::PathExists(outside_.Append("plist")));
}

TEST_F(MagicanUninstallPathsTest, AFileTargetNeverRemovesADirectory) {
  const base::FilePath dir = home_.Append("not-a-file");
  Write(dir.Append("keep.txt"), "keep");
  const DeletionResult result =
      Delete(DeletionTarget{DeletionKind::kFile, dir}, roots_);
  EXPECT_FALSE(result.ok);
  EXPECT_FALSE(result.error.empty());
  EXPECT_TRUE(base::PathExists(dir.Append("keep.txt")));
  // A link target that is no longer a link is not removed either.
  EXPECT_FALSE(Delete(DeletionTarget{DeletionKind::kLink, dir}, roots_).ok);
  EXPECT_TRUE(base::PathExists(dir.Append("keep.txt")));
  // Nothing there.
  const DeletionResult missing = Delete(
      DeletionTarget{DeletionKind::kFile, home_.Append("missing")}, roots_);
  EXPECT_FALSE(missing.ok);
  EXPECT_TRUE(missing.not_found);
}

TEST_F(MagicanUninstallPathsTest, TheInstallPrefixIsATreeOrALink) {
  const base::FilePath prefix = home_.Append(".magician");
  Write(prefix.Append("MANIFEST.yaml"), "version: 1");
  Write(prefix.Append("bin").Append("magician.bin"), "x");
  const auto target = ResolveInstallPrefix(prefix, roots_);
  ASSERT_TRUE(target.has_value());
  EXPECT_EQ(target->kind, DeletionKind::kTree);
  EXPECT_TRUE(Delete(*target, roots_).ok);
  EXPECT_FALSE(base::PathExists(prefix));

  // Rust's remove_dir_all removes a symlinked prefix itself.
  Write(outside_.Append("pkg").Append("MANIFEST.yaml"), "version: 1");
  ASSERT_TRUE(base::CreateSymbolicLink(outside_.Append("pkg"), prefix));
  const auto link = ResolveInstallPrefix(prefix, roots_);
  ASSERT_TRUE(link.has_value());
  EXPECT_EQ(link->kind, DeletionKind::kLink);
  EXPECT_TRUE(Delete(*link, roots_).ok);
  EXPECT_TRUE(base::PathExists(outside_.Append("pkg").Append("MANIFEST.yaml")));

  EXPECT_EQ(ResolveInstallPrefix(home_, roots_).error(),
            DeletionRefusal::kOutsideRoots);
  EXPECT_EQ(ResolveInstallPrefix(home_.DirName(), roots_).error(),
            DeletionRefusal::kOutsideRoots);
  EXPECT_EQ(ResolveInstallPrefix(base::FilePath("/"), roots_).error(),
            DeletionRefusal::kOutsideRoots);
  EXPECT_EQ(ResolveInstallPrefix(base::FilePath(".magician"), roots_).error(),
            DeletionRefusal::kOutsideRoots);
  EXPECT_EQ(ResolveInstallPrefix(support_, roots_).error(),
            DeletionRefusal::kNeverDeleted);
}

}  // namespace
}  // namespace magican::runtime
