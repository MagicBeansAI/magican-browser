// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/desktop_retire/retire_runner.h"

#include <unistd.h>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/callback.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/test/bind.h"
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
        args.back().find("ai.magicbeans.magican.backend") != std::string::npos;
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
        if (on_backend_bootstrap) {
          on_backend_bootstrap.Run();
        }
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
  base::RepeatingClosure on_backend_bootstrap;
};

class FakeOs : public RetireOs {
 public:
  explicit FakeOs(base::FilePath trash) : trash_(std::move(trash)) {}

  std::optional<std::string> BundleIdentifier(
      const base::FilePath& bundle) override {
    // Only the fixture's bundles: never a real /Applications read.
    if (!Known(identifiers, bundle)) {
      return std::nullopt;
    }
    const auto plist = ReadSmallRegularFile(
        bundle.Append("Contents").Append("Info.plist"), 4096);
    return plist ? PlistStringValue(*plist, "CFBundleIdentifier")
                 : std::nullopt;
  }
  bool IsSignedDesktop(const base::FilePath& bundle) override {
    return Known(signed_bundles, bundle);
  }
  bool IsSignedDesktopProcess(pid_t pid) override {
    return std::ranges::contains(signed_pids, pid);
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

  // Paths BundleIdentifier may read, and the ones signed as Desktop.
  std::vector<base::FilePath> identifiers;
  std::vector<base::FilePath> signed_bundles;
  // Running processes that pass Desktop's signature check.
  std::vector<pid_t> signed_pids;
  bool running = false;
  bool quits = true;
  bool trash_works = true;
  int quit_calls = 0;
  int register_calls = 0;
  int unregister_calls = 0;
  FakeLaunchctl launchctl;

 private:
  // By path, or by real path when it exists (a bundle reached through a
  // symlinked folder).
  static bool Known(const std::vector<base::FilePath>& list,
                    const base::FilePath& path) {
    if (std::ranges::contains(list, path)) {
      return true;
    }
    const base::FilePath real = base::MakeAbsoluteFilePath(path);
    return !real.empty() && std::ranges::contains(list, real);
  }

  base::FilePath trash_;
};

class DesktopRetireRunnerTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(temp_.CreateUniqueTempDir());
    // Real path (/var is a link to /private/var), so resolved and given
    // paths agree.
    base_ = base::MakeAbsoluteFilePath(temp_.GetPath());
    home_ = base_.Append("home");
    root_ = home_.Append("MagicianNotes");
    ASSERT_TRUE(base::CreateDirectory(root_));
    ASSERT_TRUE(base::CreateDirectory(home_.Append("Library/LaunchAgents")));
    // The browser's own bundle, inside the fixture too.
    own_bundle_ = base_.Append("Own/Magican.app");
    paths_ = RetirePathsFor(home_, root_, own_bundle_, std::nullopt);
    os_.emplace(home_.Append(".Trash"));
  }

  base::FilePath MakeBundle(const base::FilePath& bundle,
                            std::string_view identifier,
                            bool desktop_signed = true) {
    EXPECT_TRUE(base::CreateDirectory(bundle.Append("Contents/MacOS")));
    EXPECT_TRUE(base::WriteFile(
        bundle.Append("Contents/Info.plist"),
        base::StrCat({"<plist><dict><key>CFBundleIdentifier</key><string>",
                      identifier, "</string></dict></plist>"})));
    os_->identifiers.push_back(bundle);
    std::erase(os_->signed_bundles, bundle);
    if (desktop_signed && identifier == kDesktopBundleId) {
      os_->signed_bundles.push_back(bundle);
    }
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
                      bundle.value(), "</string></array></dict></plist>"})));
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
  base::FilePath base_;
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
  const RunResult result = RunRetirement(plan, footprint, paths_, *os_, now_);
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
  const base::FilePath desktop =
      MakeBundle(home_.Append("Applications/Magican.app"), kDesktopBundleId);
  WriteLoginItem(desktop);
  WriteBackend(desktop);
  ASSERT_TRUE(base::WriteFile(paths_.legacy_agent_plist, "<plist/>"));
  os_->running = true;
  BundleProbe probe;
  probe.running = {{4242, desktop}};
  os_->signed_pids = {4242};

  const Footprint footprint = CollectFootprint(probe, paths_, *os_);
  ASSERT_EQ(footprint.bundles.size(), 1u);
  EXPECT_TRUE(footprint.bundles[0].removable);
  EXPECT_TRUE(footprint.running);
  EXPECT_FALSE(footprint.unverified_present);
  const RetirePlan plan = PlanRetirement(footprint);
  ASSERT_TRUE(plan.needs_consent);
  EXPECT_TRUE(plan.Has(Step::kQuitDesktop));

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
  EXPECT_TRUE(std::ranges::contains(
      os_->launchctl.calls,
      base::StrCat({"bootout gui/501 ", paths_.login_item_plist.value()})));
  // The backend no longer watches Desktop and was reloaded once.
  const std::optional<std::string> backend = Read(paths_.backend_plist);
  ASSERT_TRUE(backend);
  EXPECT_FALSE(SupervisesDesktop(*backend));
  EXPECT_NE(backend->find("--manage-desktop=0"), std::string::npos);
  EXPECT_TRUE(os_->launchctl.backend_loaded);
  EXPECT_TRUE(std::ranges::contains(os_->launchctl.calls,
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
  const base::FilePath desktop =
      MakeBundle(home_.Append("Applications/Magican.app"), kDesktopBundleId);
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

TEST_F(DesktopRetireRunnerTest,
       TheGuardUsesTheSupervisorsMarkerAndSparesDesktop) {
  const base::FilePath desktop =
      MakeBundle(home_.Append("Applications/Magican.app"), kDesktopBundleId);
  WriteBackend(desktop);
  Footprint footprint = CollectFootprint(BundleProbe(), paths_, *os_);
  EXPECT_TRUE(footprint.supervised_bundle_is_desktop);
  EXPECT_FALSE(RelaunchGuardNeeded(footprint)) << "a real Desktop crash still "
                                                  "relaunches it";
  EXPECT_TRUE(WriteRelaunchGuard(footprint, paths_));
  EXPECT_FALSE(base::PathExists(paths_.quit_marker));

  const base::FilePath custom = base_.Append("custom/quit");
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
  const base::FilePath nested =
      MakeBundle(own_bundle_.Append("Contents/Helpers/Magican Helper.app"),
                 kDesktopBundleId);
  const base::FilePath trashed =
      MakeBundle(home_.Append(".Trash/Magican.app"), kDesktopBundleId);
  BundleProbe probe;
  probe.registered = {own_bundle_, nested, trashed,
                      base::FilePath("/Volumes/Magican/Magican.app")};
  const Footprint footprint = CollectFootprint(probe, paths_, *os_);
  EXPECT_TRUE(footprint.bundles.empty());
  EXPECT_TRUE(footprint.unverified_bundles.empty());
  EXPECT_FALSE(DesktopPresent(footprint));
}

// DMG case with Desktop still running: Finder replaced the bundle, so the
// old process reports the browser's own path, and nothing on disk can
// vouch for it. It is verified by process; failing that, it is an
// unverified running copy, never "gone" (Fable r3-1).
TEST_F(DesktopRetireRunnerTest,
       ADesktopRunningFromTheReplacedPathHoldsTheMarkers) {
  MakeBundle(own_bundle_, kBrowserBundleId);
  BundleProbe probe;
  probe.running = {{5151, own_bundle_}};
  Footprint footprint = CollectFootprint(probe, paths_, *os_);
  EXPECT_FALSE(footprint.running);
  EXPECT_TRUE(footprint.unverified_running);
  EXPECT_TRUE(footprint.unverified_bundles.empty())
      << "the browser's bundle is never named as a copy";
  RetirePlan plan = PlanRetirement(footprint);
  EXPECT_FALSE(plan.needs_consent);
  EXPECT_TRUE(plan.markers_to_write.empty());
  EXPECT_FALSE(plan.Has(Step::kWriteOwnerMarkers));
  EXPECT_TRUE(plan.Has(Step::kReportUnverified));
  EXPECT_EQ(UnverifiedNoticeFor(plan).lines,
            std::vector<ConsentLine>{ConsentLine::kUnverifiedRunning});
  RunRetirement(plan, footprint, paths_, *os_, now_);
  for (OwnerMarker marker : kAllOwnerMarkers) {
    EXPECT_EQ(MarkerContents(marker), std::nullopt) << OwnerMarkerName(marker);
  }

  // Its process still carries Desktop's signature: it is Desktop, and the
  // consented run quits it before any marker.
  os_->signed_pids = {5151};
  os_->running = true;
  footprint = CollectFootprint(probe, paths_, *os_);
  EXPECT_TRUE(footprint.running);
  EXPECT_FALSE(footprint.unverified_running);
  plan = PlanRetirement(footprint);
  ASSERT_TRUE(plan.needs_consent);
  EXPECT_TRUE(plan.Has(Step::kQuitDesktop));
  RunRetirement(plan, footprint, paths_, *os_, now_);
  EXPECT_EQ(os_->quit_calls, 1);
  EXPECT_EQ(MarkerContents(OwnerMarker::kRuntimeLifecycle), "browser\n");
}

// An unbundled build (no ID, no path) also holds the markers.
TEST_F(DesktopRetireRunnerTest, AnUnbundledRunningBuildHoldsTheMarkers) {
  BundleProbe probe;
  probe.running = {{6262, base::FilePath()}};
  const Footprint footprint = CollectFootprint(probe, paths_, *os_);
  EXPECT_TRUE(footprint.unverified_running);
  EXPECT_FALSE(PlanRetirement(footprint).Has(Step::kWriteOwnerMarkers));
}

TEST_F(DesktopRetireRunnerTest, AFailedTrashIsReportedOnceAndNotRetried) {
  const base::FilePath desktop =
      MakeBundle(home_.Append("Applications/Magican.app"), kDesktopBundleId);
  os_->trash_works = false;
  const RunResult result = Retire();
  ASSERT_EQ(result.failures.size(), 1u);
  EXPECT_NE(result.failures[0].find(DialogPath(desktop)), std::string::npos);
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
  const base::FilePath desktop =
      MakeBundle(home_.Append("Applications/Magican.app"), kDesktopBundleId);
  WriteLoginItem(desktop);
  WriteBackend(desktop);
  ASSERT_TRUE(base::CreateDirectory(root_.Append("run")));
  ASSERT_TRUE(
      base::WriteFile(root_.Append("run/edge-client.owner"), "tauri\n"));
  ASSERT_TRUE(Retire().failures.empty());
  ASSERT_FALSE(base::PathExists(desktop));

  // The backend, whose supervisor may launch the old app, comes back only
  // after the markers have (Fable r1 #1).
  std::optional<std::string> host_marker_at_backend_start = "unset";
  os_->launchctl.on_backend_bootstrap = base::BindLambdaForTesting([&] {
    host_marker_at_backend_start = MarkerContents(OwnerMarker::kHostGateway);
  });
  const size_t calls_before = os_->launchctl.calls.size();
  const RunResult result = RunRollback(paths_, *os_);
  EXPECT_TRUE(result.failures.empty()) << result.failures.front();
  EXPECT_TRUE(result.restart_browser);
  EXPECT_TRUE(result.rolled_back) << "the closing notice is shown";
  EXPECT_EQ(host_marker_at_backend_start, std::nullopt);
  // The login item is restored as a file only: nothing starts the old app
  // while this browser still holds :3017.
  for (size_t i = calls_before; i < os_->launchctl.calls.size(); ++i) {
    EXPECT_EQ(os_->launchctl.calls[i].find(paths_.login_item_plist.value()),
              std::string::npos)
        << os_->launchctl.calls[i];
  }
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
  EXPECT_TRUE(record->markers.empty());
  EXPECT_TRUE(record->trashed.empty());
  // A second rollback does nothing.
  EXPECT_FALSE(RunRollback(paths_, *os_).restart_browser);

  // Nor does an ordinary start, even with the old app gone again: the
  // markers are never handed back silently (Fable r1 #3).
  ASSERT_TRUE(base::DeletePathRecursively(desktop));
  ASSERT_TRUE(base::DeleteFile(paths_.login_item_plist));
  const Footprint after = CollectFootprint(BundleProbe(), paths_, *os_);
  EXPECT_TRUE(PlanRetirement(after).empty());
  EXPECT_FALSE(RelaunchGuardNeeded(after));
  EXPECT_EQ(MarkerContents(OwnerMarker::kHostGateway), std::nullopt);
}

TEST_F(DesktopRetireRunnerTest, APartialRollbackIsKeptAndResumed) {
  // DMG case: the recorded path holds the browser at retirement time.
  const base::FilePath app_path = home_.Append("Applications/Magican.app");
  MakeBundle(app_path, kBrowserBundleId);
  WriteBackend(app_path);
  ASSERT_TRUE(Retire().failures.empty());

  // Restored before the old app is reinstalled: supervision must wait.
  RunResult result = RunRollback(paths_, *os_);
  EXPECT_FALSE(result.failures.empty());
  EXPECT_FALSE(SupervisesDesktop(*Read(paths_.backend_plist)));
  std::optional<RetireRecord> record = ReadRecord(paths_.support);
  ASSERT_TRUE(record);
  EXPECT_EQ(record->state, RetireState::kRollbackPartial);
  EXPECT_TRUE(record->backend_plist);
  EXPECT_TRUE(record->markers.empty()) << "the markers are already back";
  // Suppressed meanwhile: no silent handover, no dialog.
  EXPECT_TRUE(
      PlanRetirement(CollectFootprint(BundleProbe(), paths_, *os_)).empty());
  EXPECT_EQ(ShouldAsk(record, now_), PromptDecision::kNever);

  // The old app is reinstalled; the next restore finishes the job.
  ASSERT_TRUE(base::DeletePathRecursively(app_path));
  MakeBundle(app_path, kDesktopBundleId);
  result = RunRollback(paths_, *os_);
  EXPECT_TRUE(result.failures.empty()) << result.failures.front();
  EXPECT_TRUE(SupervisesDesktop(*Read(paths_.backend_plist)));
  record = ReadRecord(paths_.support);
  ASSERT_TRUE(record);
  EXPECT_EQ(record->state, RetireState::kRolledBack);
}

TEST_F(DesktopRetireRunnerTest, RollbackWithoutARecordIsReported) {
  const RunResult result = RunRollback(paths_, *os_);
  ASSERT_EQ(result.failures.size(), 1u);
  EXPECT_FALSE(result.restart_browser);
  EXPECT_FALSE(ReadRecord(paths_.support));
}

TEST_F(DesktopRetireRunnerTest, AnUnwritableRecordStopsBeforeAnyChange) {
  const base::FilePath desktop =
      MakeBundle(home_.Append("Applications/Magican.app"), kDesktopBundleId);
  WriteLoginItem(desktop);
  os_->running = true;
  // A file where the record's folder goes: every record write fails.
  ASSERT_TRUE(base::CreateDirectory(paths_.support));
  ASSERT_TRUE(base::WriteFile(RetirementDirectory(paths_.support), "x"));

  const RunResult result = Retire();
  EXPECT_TRUE(result.aborted);
  EXPECT_TRUE(result.record_failed);
  EXPECT_EQ(os_->quit_calls, 0);
  EXPECT_TRUE(base::PathExists(desktop));
  EXPECT_TRUE(base::PathExists(paths_.login_item_plist));
  for (OwnerMarker marker : kAllOwnerMarkers) {
    EXPECT_EQ(MarkerContents(marker), std::nullopt) << OwnerMarkerName(marker);
  }
}

TEST_F(DesktopRetireRunnerTest, AnInterruptedLoginItemHandoverIsResumed) {
  // A consented run moved Desktop's enabled login item, then crashed before
  // registering the browser.
  RetireRecord record;
  record.state = RetireState::kPending;
  record.login_item = MovedPlist{paths_.login_item_plist,
                                 BackupDirectory(paths_.support).Append("x")};
  record.login_item_enabled = true;
  ASSERT_TRUE(WriteRecord(paths_.support, record));

  const Footprint footprint = CollectFootprint(BundleProbe(), paths_, *os_);
  const RetirePlan plan = PlanRetirement(footprint);
  EXPECT_FALSE(plan.needs_consent);
  EXPECT_TRUE(plan.Has(Step::kRegisterLoginItem));
  RunRetirement(plan, footprint, paths_, *os_, now_);
  EXPECT_EQ(os_->register_calls, 1);
  EXPECT_TRUE(ReadRecord(paths_.support)->registered_login_item);
}

TEST_F(DesktopRetireRunnerTest,
       AnUnsignedCopyIsNeverShownOrMovedAndBlocksHandover) {
  const base::FilePath copy =
      MakeBundle(home_.Append("Applications/Magican.app"), kDesktopBundleId,
                 /*desktop_signed=*/false);
  const Footprint footprint = CollectFootprint(BundleProbe(), paths_, *os_);
  EXPECT_TRUE(footprint.bundles.empty());
  EXPECT_TRUE(footprint.unverified_present);
  EXPECT_EQ(footprint.unverified_bundles, std::vector<base::FilePath>{copy});
  EXPECT_FALSE(DesktopPresent(footprint)) << "no consent dialog for it";
  // The browser still takes the duties over, after a notice naming the copy
  // (Fable r2-2).
  const RetirePlan plan = PlanRetirement(footprint);
  EXPECT_FALSE(plan.needs_consent);
  EXPECT_TRUE(plan.Has(Step::kWriteOwnerMarkers));
  EXPECT_TRUE(plan.Has(Step::kReportUnverified));
  const ConsentContent notice = UnverifiedNoticeFor(plan);
  EXPECT_EQ(notice.lines,
            std::vector<ConsentLine>{ConsentLine::kUnverifiedCopies});
  EXPECT_EQ(notice.unverified, std::vector<std::string>{DialogPath(copy)});
  RunRetirement(plan, footprint, paths_, *os_, now_);
  EXPECT_TRUE(base::PathExists(copy)) << "never moved";
  EXPECT_EQ(MarkerContents(OwnerMarker::kRuntimeLifecycle), "browser\n");
  EXPECT_TRUE(
      std::ranges::contains(ReadRecord(paths_.support)->unverified_reported, copy));
  // Named once: the next start has nothing to do.
  EXPECT_TRUE(
      PlanRetirement(CollectFootprint(BundleProbe(), paths_, *os_)).empty());
}

TEST_F(DesktopRetireRunnerTest,
       ARunningUnsignedCopyHoldsTheMarkersAndIsNotQuit) {
  const base::FilePath copy =
      MakeBundle(home_.Append("Applications/Magican.app"), kDesktopBundleId,
                 /*desktop_signed=*/false);
  WriteLoginItem(copy);
  BundleProbe probe;
  probe.running = {{4343, copy}};
  const Footprint footprint = CollectFootprint(probe, paths_, *os_);
  EXPECT_FALSE(footprint.running) << "only a signed instance is Desktop";
  EXPECT_TRUE(footprint.unverified_running);
  const RetirePlan plan = PlanRetirement(footprint);
  ASSERT_TRUE(plan.needs_consent) << "its login item is still Desktop's";
  EXPECT_TRUE(plan.markers_to_write.empty());
  EXPECT_FALSE(plan.Has(Step::kQuitDesktop));
  const ConsentContent content = ConsentContentFor(plan, footprint.running);
  EXPECT_FALSE(std::ranges::contains(content.lines, ConsentLine::kLeftovers))
      << "never \"was replaced\" while a copy exists";
  EXPECT_TRUE(std::ranges::contains(content.lines, ConsentLine::kUnverifiedCopies));
  EXPECT_TRUE(std::ranges::contains(content.lines, ConsentLine::kUnverifiedRunning));
  RunRetirement(plan, footprint, paths_, *os_, now_);
  EXPECT_EQ(os_->quit_calls, 0);
  // Its login item is moved but its job is not booted out, which could end
  // the copy the dialog says is unchanged.
  EXPECT_FALSE(base::PathExists(paths_.login_item_plist));
  EXPECT_FALSE(std::ranges::contains(
      os_->launchctl.calls,
      base::StrCat({"bootout gui/501 ", paths_.login_item_plist.value()})));
  for (OwnerMarker marker : kAllOwnerMarkers) {
    EXPECT_EQ(MarkerContents(marker), std::nullopt) << OwnerMarkerName(marker);
  }
}

TEST_F(DesktopRetireRunnerTest, ACopyOutsideApplicationsIsListedNotMoved) {
  // On another volume or in Downloads: still Desktop, never trashed.
  const base::FilePath copy =
      MakeBundle(base_.Append("OtherDrive/Magican.app"), kDesktopBundleId);
  BundleProbe probe;
  probe.registered = {copy};
  const Footprint footprint = CollectFootprint(probe, paths_, *os_);
  ASSERT_EQ(footprint.bundles.size(), 1u);
  EXPECT_FALSE(footprint.bundles[0].removable);
  const RetirePlan plan = PlanRetirement(footprint);
  EXPECT_TRUE(plan.needs_consent) << "never a silent handover";
  EXPECT_TRUE(plan.bundles_to_trash.empty());
  const ConsentContent content = ConsentContentFor(plan, false);
  EXPECT_FALSE(std::ranges::contains(content.lines, ConsentLine::kLeftovers));
  EXPECT_EQ(content.left_in_place, std::vector<std::string>{DialogPath(copy)});
}

TEST_F(DesktopRetireRunnerTest,
       ASymlinkedApplicationsFolderIsNeverTrashedThrough) {
  // ~/Applications links to another folder holding a signed Desktop.
  const base::FilePath real =
      MakeBundle(base_.Append("Elsewhere/Magican.app"), kDesktopBundleId);
  ASSERT_TRUE(base::CreateSymbolicLink(base_.Append("Elsewhere"),
                                       home_.Append("Applications")));
  const base::FilePath through = home_.Append("Applications/Magican.app");
  EXPECT_EQ(ResolvedRemovableBundle(through, home_), std::nullopt);
  const Footprint footprint = CollectFootprint(BundleProbe(), paths_, *os_);
  ASSERT_EQ(footprint.bundles.size(), 1u);
  EXPECT_FALSE(footprint.bundles[0].removable);
  Retire();
  EXPECT_TRUE(base::PathExists(real));
}

}  // namespace
}  // namespace magican::desktop_retire
