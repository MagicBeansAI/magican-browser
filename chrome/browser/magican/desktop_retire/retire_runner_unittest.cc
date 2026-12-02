// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/desktop_retire/retire_runner.h"

#include <unistd.h>

#include <optional>
#include <string>
#include <vector>

#include "base/containers/contains.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "chrome/browser/magican/desktop_retire/retire_files.h"
#include "chrome/browser/magican/desktop_retire/retire_plan.h"
#include "chrome/browser/magican/runtime/launch_agent_mac.h"
#include "testing/gtest/include/gtest/gtest.h"

// The whole flow on a temporary home with synthetic plists, bundles and
// markers, through a fake OS seam. No real LaunchAgent, bundle, Keychain
// item or user file is read or written.
namespace magican::desktop_retire {
namespace {

// Answers launchctl like launchd would for one backend job: `print`
// succeeds while it is loaded, `bootout` unloads it, `bootstrap` loads it,
// `kickstart` succeeds only while it is loaded.
class FakeLaunchctl : public runtime::LaunchctlRunner {
 public:
  runtime::LaunchctlResult Run(const std::vector<std::string>& args) override {
    calls.push_back(base::JoinString(args, " "));
    runtime::LaunchctlResult result;
    const std::string& verb = args.front();
    const bool backend =
        base::Contains(args.back(), "ai.magicbeans.magican.backend");
    if (verb == "print") {
      result.success = backend_loaded;
    } else if (verb == "bootout") {
      if (backend) {
        backend_loaded = false;
      }
      result.success = true;
    } else if (verb == "bootstrap") {
      if (backend) {
        backend_loaded = true;
      }
      result.success = true;
    } else if (verb == "kickstart") {
      result.success = backend_loaded;
    } else {
      result.success = true;
    }
    return result;
  }

  bool backend_loaded = true;
  std::vector<std::string> calls;
};

class FakeOs : public RetireOs {
 public:
  explicit FakeOs(base::FilePath trash) : trash_(std::move(trash)) {}

  std::optional<std::string> BundleIdentifier(
      const base::FilePath& bundle) override {
    // Only the fixture's bundles: never a real /Applications read.
    if (!base::Contains(identifiers, bundle)) {
      return std::nullopt;
    }
    const auto plist = ReadSmallRegularFile(
        bundle.Append("Contents").Append("Info.plist"), 4096);
    return plist ? PlistStringValue(*plist, "CFBundleIdentifier")
                 : std::nullopt;
  }
  bool DesktopRunning() override { return running; }
  bool QuitDesktop() override {
    ++quit_calls;
    if (quits) {
      running = false;
    }
    return quits;
  }
  std::optional<base::FilePath> MoveToTrash(
      const base::FilePath& bundle) override {
    if (!trash_works) {
      return std::nullopt;
    }
    const base::FilePath to = trash_.Append(bundle.BaseName());
    if (!base::CreateDirectory(trash_) || !base::Move(bundle, to)) {
      return std::nullopt;
    }
    return to;
  }
  bool PutBack(const TrashedBundle& bundle) override {
    return !base::PathExists(bundle.from) && base::Move(bundle.to, bundle.from);
  }
  bool RegisterLoginItem() override {
    ++register_calls;
    return true;
  }
  bool UnregisterLoginItem() override {
    ++unregister_calls;
    return true;
  }
  runtime::LaunchctlRunner& Launchctl() override { return launchctl; }
  uid_t Uid() override { return 501; }

  // Paths BundleIdentifier may read.
  std::vector<base::FilePath> identifiers;
  bool running = false;
  bool quits = true;
  bool trash_works = true;
  int quit_calls = 0;
  int register_calls = 0;
  int unregister_calls = 0;
  FakeLaunchctl launchctl;

 private:
  base::FilePath trash_;
};

class DesktopRetireRunnerTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(temp_.CreateUniqueTempDir());
    home_ = temp_.GetPath().Append("home");
    root_ = home_.Append("MagicianNotes");
    ASSERT_TRUE(base::CreateDirectory(root_));
    ASSERT_TRUE(base::CreateDirectory(home_.Append("Library/LaunchAgents")));
    // The browser's own bundle, inside the fixture too.
    own_bundle_ = temp_.GetPath().Append("Own/Magican.app");
    paths_ = RetirePathsFor(home_, root_, own_bundle_, std::nullopt);
    os_.emplace(home_.Append(".Trash"));
  }

  base::FilePath MakeBundle(const base::FilePath& bundle,
                            std::string_view identifier) {
    EXPECT_TRUE(base::CreateDirectory(bundle.Append("Contents/MacOS")));
    EXPECT_TRUE(base::WriteFile(
        bundle.Append("Contents/Info.plist"),
        base::StrCat({"<plist><dict><key>CFBundleIdentifier</key><string>",
                      identifier, "</string></dict></plist>"})));
    os_->identifiers.push_back(bundle);
    return bundle;
  }

  void WriteLoginItem(const base::FilePath& bundle) {
    ASSERT_TRUE(base::WriteFile(
        paths_.login_item_plist,
        base::StrCat({"<plist><dict><key>Label</key><string>Magican</string>"
                      "<key>ProgramArguments</key><array><string>",
                      bundle.value(),
                      "/Contents/MacOS/magician-desktop</string></array>"
                      "<key>RunAtLoad</key><true/></dict></plist>"})));
  }

  void WriteBackend(const base::FilePath& bundle) {
    ASSERT_TRUE(base::WriteFile(
        paths_.backend_plist,
        base::StrCat({"<plist><dict><key>Label</key><string>"
                      "ai.magicbeans.magican.backend</string>"
                      "<key>ProgramArguments</key><array>"
                      "<string>/p/magic-supervisor.bin</string>"
                      "<string>--desktop-app</string><string>",
                      bundle.value(),
                      "</string></array></dict></plist>"})));
  }

  std::optional<std::string> Read(const base::FilePath& path) {
    return ReadSmallRegularFile(path, 1024 * 1024);
  }

  std::optional<std::string> MarkerContents(OwnerMarker marker) {
    return Read(
        OwnerMarkerPath(marker, paths_.support, root_, paths_.app_data));
  }

  RunResult Retire() {
    const Footprint footprint = CollectFootprint(BundleProbe(), paths_, *os_);
    return RunRetirement(PlanRetirement(footprint), footprint, paths_, *os_,
                         now_);
  }

  base::ScopedTempDir temp_;
  base::FilePath home_;
  base::FilePath root_;
  base::FilePath own_bundle_;
  RetirePaths paths_;
  std::optional<FakeOs> os_;
  const base::Time now_ = base::Time::FromSecondsSinceUnixEpoch(1'800'000'000);
};

TEST_F(DesktopRetireRunnerTest, FreshInstallHandsOverSilently) {
  const Footprint footprint = CollectFootprint(BundleProbe(), paths_, *os_);
  EXPECT_FALSE(DesktopPresent(footprint));
  const RetirePlan plan = PlanRetirement(footprint);
  EXPECT_FALSE(plan.needs_consent);
  const RunResult result =
      RunRetirement(plan, footprint, paths_, *os_, now_);
  EXPECT_TRUE(result.failures.empty());
  EXPECT_FALSE(result.restart_browser);
  for (OwnerMarker marker : kAllOwnerMarkers) {
    EXPECT_EQ(MarkerContents(marker), "browser\n") << OwnerMarkerName(marker);
  }
  EXPECT_EQ(os_->quit_calls, 0);
  EXPECT_TRUE(os_->launchctl.calls.empty());

  const std::optional<RetireRecord> record = ReadRecord(paths_.support);
  ASSERT_TRUE(record);
  EXPECT_EQ(record->state, RetireState::kDone);
  ASSERT_EQ(record->markers.size(), 4u);
  for (const MarkerPrior& prior : record->markers) {
    EXPECT_EQ(prior.contents, std::nullopt);
  }

  // A second start finds nothing to do.
  EXPECT_TRUE(
      PlanRetirement(CollectFootprint(BundleProbe(), paths_, *os_)).empty());
}

TEST_F(DesktopRetireRunnerTest, NoRuntimeRootYetLeavesRootMarkersForLater) {
  ASSERT_TRUE(base::DeletePathRecursively(root_));
  Retire();
  EXPECT_EQ(MarkerContents(OwnerMarker::kRuntimeLifecycle), "browser\n");
  EXPECT_EQ(MarkerContents(OwnerMarker::kAppsOwner), "browser\n");
  EXPECT_FALSE(base::PathExists(root_)) << "retirement never creates a root";

  // Setup creates the root; the next start hands it over.
  ASSERT_TRUE(base::CreateDirectory(root_));
  Retire();
  EXPECT_EQ(MarkerContents(OwnerMarker::kHostGateway), "browser\n");
  EXPECT_EQ(MarkerContents(OwnerMarker::kEdgeClient), "browser\n");
}

TEST_F(DesktopRetireRunnerTest, RetiresARunningInstalledDesktop) {
  const base::FilePath desktop = MakeBundle(
      home_.Append("Applications/Magican.app"), kDesktopBundleId);
  WriteLoginItem(desktop);
  WriteBackend(desktop);
  ASSERT_TRUE(base::WriteFile(paths_.legacy_agent_plist, "<plist/>"));
  os_->running = true;

  const Footprint footprint = CollectFootprint(BundleProbe(), paths_, *os_);
  ASSERT_EQ(footprint.bundles.size(), 1u);
  EXPECT_TRUE(footprint.bundles[0].removable);
  const RetirePlan plan = PlanRetirement(footprint);
  ASSERT_TRUE(plan.needs_consent);

  const RunResult result = RunRetirement(plan, footprint, paths_, *os_, now_);
  EXPECT_TRUE(result.failures.empty()) << result.failures.front();
  EXPECT_FALSE(result.aborted);
  EXPECT_TRUE(result.restart_browser);
  EXPECT_EQ(os_->quit_calls, 1);
  EXPECT_EQ(os_->register_calls, 1);

  // The supervisor reads the quit as deliberate.
  EXPECT_TRUE(Read(paths_.quit_marker));
  // Both agents unloaded and moved under backup/.
  EXPECT_FALSE(base::PathExists(paths_.login_item_plist));
  EXPECT_FALSE(base::PathExists(paths_.legacy_agent_plist));
  EXPECT_TRUE(base::Contains(
      os_->launchctl.calls,
      base::StrCat({"bootout gui/501 ", paths_.login_item_plist.value()})));
  // The backend no longer watches Desktop and was reloaded once.
  const std::optional<std::string> backend = Read(paths_.backend_plist);
  ASSERT_TRUE(backend);
  EXPECT_FALSE(SupervisesDesktop(*backend));
  EXPECT_NE(backend->find("--manage-desktop=0"), std::string::npos);
  EXPECT_TRUE(os_->launchctl.backend_loaded);
  EXPECT_TRUE(base::Contains(os_->launchctl.calls,
                             "bootout gui/501/ai.magicbeans.magican.backend"));
  // The bundle is in the Trash.
  EXPECT_FALSE(base::PathExists(desktop));
  for (OwnerMarker marker : kAllOwnerMarkers) {
    EXPECT_EQ(MarkerContents(marker), "browser\n") << OwnerMarkerName(marker);
  }

  const std::optional<RetireRecord> record = ReadRecord(paths_.support);
  ASSERT_TRUE(record);
  EXPECT_EQ(record->state, RetireState::kDone);
  EXPECT_EQ(record->asked_at, now_);
  ASSERT_EQ(record->trashed.size(), 1u);
  EXPECT_EQ(record->trashed[0].from, desktop);
  ASSERT_TRUE(record->login_item);
  EXPECT_TRUE(base::PathExists(record->login_item->backup));
  ASSERT_TRUE(record->backend_plist);
  EXPECT_TRUE(SupervisesDesktop(*Read(record->backend_plist->backup)));
  EXPECT_TRUE(record->registered_login_item);

  // Idempotent: nothing of Desktop is left, nothing more to do.
  const Footprint after = CollectFootprint(BundleProbe(), paths_, *os_);
  EXPECT_FALSE(DesktopPresent(after));
  EXPECT_TRUE(PlanRetirement(after).empty());
}

TEST_F(DesktopRetireRunnerTest, ADesktopThatWontQuitChangesNothing) {
  const base::FilePath desktop = MakeBundle(
      home_.Append("Applications/Magican.app"), kDesktopBundleId);
  WriteLoginItem(desktop);
  os_->running = true;
  os_->quits = false;

  const RunResult result = Retire();
  EXPECT_TRUE(result.aborted);
  EXPECT_FALSE(result.restart_browser);
  EXPECT_EQ(result.failures.size(), 1u);
  EXPECT_TRUE(base::PathExists(desktop));
  EXPECT_TRUE(base::PathExists(paths_.login_item_plist));
  for (OwnerMarker marker : kAllOwnerMarkers) {
    EXPECT_EQ(MarkerContents(marker), std::nullopt)
        << "no marker while Desktop runs: " << OwnerMarkerName(marker);
  }
  const std::optional<RetireRecord> record = ReadRecord(paths_.support);
  ASSERT_TRUE(record);
  EXPECT_EQ(record->state, RetireState::kPending);
}

TEST_F(DesktopRetireRunnerTest, DmgReplacedBundleRetiresTheLeftovers) {
  // The recorded path now holds the browser.
  const base::FilePath replaced =
      MakeBundle(home_.Append("Applications/Magican.app"), kBrowserBundleId);
  WriteLoginItem(replaced);
  WriteBackend(replaced);

  const Footprint footprint = CollectFootprint(BundleProbe(), paths_, *os_);
  EXPECT_TRUE(footprint.bundles.empty()) << "the browser is never Desktop";
  // Before any consent: an old supervisor watching the browser reads its
  // quit as deliberate.
  EXPECT_FALSE(footprint.supervised_bundle_is_desktop);
  EXPECT_TRUE(RelaunchGuardNeeded(footprint));
  EXPECT_TRUE(WriteRelaunchGuard(footprint, paths_));
  EXPECT_TRUE(Read(paths_.quit_marker));
  const RetirePlan plan = PlanRetirement(footprint);
  ASSERT_TRUE(plan.needs_consent);
  EXPECT_FALSE(plan.Has(Step::kTrashBundles));

  const RunResult result = RunRetirement(plan, footprint, paths_, *os_, now_);
  EXPECT_TRUE(result.failures.empty());
  EXPECT_EQ(os_->quit_calls, 0);
  EXPECT_TRUE(base::PathExists(replaced)) << "the browser is never trashed";
  EXPECT_FALSE(base::PathExists(paths_.login_item_plist));
  EXPECT_FALSE(SupervisesDesktop(*Read(paths_.backend_plist)));
  EXPECT_EQ(MarkerContents(OwnerMarker::kHostGateway), "browser\n");
}

TEST_F(DesktopRetireRunnerTest, TheGuardUsesTheSupervisorsMarkerAndSparesDesktop) {
  const base::FilePath desktop = MakeBundle(
      home_.Append("Applications/Magican.app"), kDesktopBundleId);
  WriteBackend(desktop);
  Footprint footprint = CollectFootprint(BundleProbe(), paths_, *os_);
  EXPECT_TRUE(footprint.supervised_bundle_is_desktop);
  EXPECT_FALSE(RelaunchGuardNeeded(footprint)) << "a real Desktop crash still "
                                                  "relaunches it";
  EXPECT_TRUE(WriteRelaunchGuard(footprint, paths_));
  EXPECT_FALSE(base::PathExists(paths_.quit_marker));

  const base::FilePath custom = temp_.GetPath().Append("custom/quit");
  footprint.backend_plist = base::StrCat(
      {"<key>ProgramArguments</key><array><string>/p/s.bin</string>"
       "<string>--desktop-app</string><string>/Elsewhere/Magican.app</string>"
       "<string>--desktop-quit-marker</string><string>",
       custom.value(), "</string></array>"});
  footprint.supervised_bundle_is_desktop = false;
  EXPECT_EQ(SupervisorQuitMarkerPath(footprint, paths_), custom);
  EXPECT_TRUE(WriteRelaunchGuard(footprint, paths_));
  EXPECT_TRUE(Read(custom));
}

TEST_F(DesktopRetireRunnerTest, OwnBundleAndIgnoredCopiesAreNeverCandidates) {
  // Whatever their plists say: our own bundle, anything inside it, a copy
  // in the Trash and one on a disk image (never read).
  MakeBundle(own_bundle_, kDesktopBundleId);
  const base::FilePath nested = MakeBundle(
      own_bundle_.Append("Contents/Helpers/Magican Helper.app"),
      kDesktopBundleId);
  const base::FilePath trashed =
      MakeBundle(home_.Append(".Trash/Magican.app"), kDesktopBundleId);
  BundleProbe probe;
  probe.registered = {own_bundle_, nested, trashed,
                      base::FilePath("/Volumes/Magican/Magican.app")};
  probe.running_bundles = {own_bundle_};
  const Footprint footprint = CollectFootprint(probe, paths_, *os_);
  EXPECT_TRUE(footprint.bundles.empty());
  EXPECT_FALSE(DesktopPresent(footprint));
}

TEST_F(DesktopRetireRunnerTest, AFailedTrashIsReportedOnceAndNotRetried) {
  const base::FilePath desktop = MakeBundle(
      home_.Append("Applications/Magican.app"), kDesktopBundleId);
  os_->trash_works = false;
  const RunResult result = Retire();
  ASSERT_EQ(result.failures.size(), 1u);
  EXPECT_NE(result.failures[0].find(desktop.value()), std::string::npos);
  EXPECT_TRUE(base::PathExists(desktop));
  // Not asked about again.
  const Footprint after = CollectFootprint(BundleProbe(), paths_, *os_);
  EXPECT_FALSE(DesktopPresent(after));
}

TEST_F(DesktopRetireRunnerTest, DeclineIsRecordedAndChangesNothing) {
  WriteLoginItem(home_.Append("Applications/Magican.app"));
  const Footprint footprint = CollectFootprint(BundleProbe(), paths_, *os_);
  ASSERT_TRUE(RecordDeclined(footprint.record, paths_, now_));
  const std::optional<RetireRecord> record = ReadRecord(paths_.support);
  ASSERT_TRUE(record);
  EXPECT_EQ(record->state, RetireState::kDeclined);
  EXPECT_EQ(ShouldAsk(record, now_ + base::Hours(1)), PromptDecision::kWait);
  EXPECT_TRUE(base::PathExists(paths_.login_item_plist));
  EXPECT_EQ(MarkerContents(OwnerMarker::kRuntimeLifecycle), std::nullopt);
}

TEST_F(DesktopRetireRunnerTest, RollbackRestoresTheOldApp) {
  const base::FilePath desktop = MakeBundle(
      home_.Append("Applications/Magican.app"), kDesktopBundleId);
  WriteLoginItem(desktop);
  WriteBackend(desktop);
  ASSERT_TRUE(base::CreateDirectory(root_.Append("run")));
  ASSERT_TRUE(
      base::WriteFile(root_.Append("run/edge-client.owner"), "tauri\n"));
  ASSERT_TRUE(Retire().failures.empty());
  ASSERT_FALSE(base::PathExists(desktop));

  const RunResult result = RunRollback(paths_, *os_);
  EXPECT_TRUE(result.failures.empty()) << result.failures.front();
  EXPECT_TRUE(result.restart_browser);
  EXPECT_TRUE(base::PathExists(desktop));
  EXPECT_TRUE(IsDesktopLoginItem(*Read(paths_.login_item_plist)));
  EXPECT_TRUE(SupervisesDesktop(*Read(paths_.backend_plist)));
  EXPECT_EQ(MarkerContents(OwnerMarker::kRuntimeLifecycle), std::nullopt);
  EXPECT_EQ(MarkerContents(OwnerMarker::kHostGateway), std::nullopt);
  EXPECT_EQ(MarkerContents(OwnerMarker::kEdgeClient), "tauri\n");
  // The Apps store cannot unlink: Desktop reads `desktop` as absent.
  EXPECT_EQ(MarkerContents(OwnerMarker::kAppsOwner), "desktop\n");
  EXPECT_EQ(os_->unregister_calls, 1);

  const std::optional<RetireRecord> record = ReadRecord(paths_.support);
  ASSERT_TRUE(record);
  EXPECT_EQ(record->state, RetireState::kRolledBack);
  EXPECT_EQ(ShouldAsk(record, now_), PromptDecision::kNever);
  // A second rollback does nothing.
  EXPECT_FALSE(RunRollback(paths_, *os_).restart_browser);
}

TEST_F(DesktopRetireRunnerTest, RollbackNeverPointsTheSupervisorAtTheBrowser) {
  const base::FilePath desktop = MakeBundle(
      home_.Append("Applications/Magican.app"), kDesktopBundleId);
  WriteBackend(desktop);
  ASSERT_TRUE(Retire().failures.empty());
  // A DMG drag put the browser where Desktop was.
  MakeBundle(desktop, kBrowserBundleId);
  const RunResult result = RunRollback(paths_, *os_);
  EXPECT_FALSE(SupervisesDesktop(*Read(paths_.backend_plist)));
  EXPECT_FALSE(result.failures.empty());
}

}  // namespace
}  // namespace magican::desktop_retire
