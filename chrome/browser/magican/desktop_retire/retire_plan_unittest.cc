// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/desktop_retire/retire_plan.h"

#include <algorithm>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "testing/gtest/include/gtest/gtest.h"

// Synthetic fixtures only: no real plist, bundle or record is read.
namespace magican::desktop_retire {
namespace {

// As tauri-plugin-autostart (auto-launch 0.5.0) writes it.
std::string LoginItem(std::string_view label, std::string_view executable) {
  return base::StrCat(
      {"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC "
       "\"-//Apple//DTD PLIST 1.0//EN\" "
       "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n<plist "
       "version=\"1.0\">\n  <dict>\n  <key>Label</key>\n  <string>",
       label, "</string>\n  <key>ProgramArguments</key>\n  <array><string>",
       executable,
       "</string></array>\n  <key>RunAtLoad</key>\n  <true/>\n  "
       "</dict>\n</plist>"});
}

// As Desktop's render_macos_service (native_runtime.rs:1703-1739) writes it.
std::string Backend(std::string_view arguments) {
  return base::StrCat(
      {"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist "
       "version=\"1.0\"><dict>\n"
       "  <key>Label</key><string>ai.magicbeans.magican.backend</string>\n"
       "  <key>ProgramArguments</key><array>",
       arguments,
       "</array>\n  <key>EnvironmentVariables</key><dict>\n"
       "    <key>MAGICIAN_ROOT_DIR</key><string>/Users/fixture/MagicianNotes"
       "</string>\n  </dict>\n  "
       "<key>RunAtLoad</key><true/>\n</dict></plist>\n"});
}

constexpr char kSupervising[] =
    "<string>/Users/fixture/.magician/magic-supervisor.bin</string>"
    "<string>--magician-config</string>"
    "<string>/Users/fixture/MagicianNotes/magician-config.yaml</string>"
    "<string>--desktop-app</string>"
    "<string>/Applications/Magican.app</string>"
    "<string>--desktop-log</string>"
    "<string>/Users/fixture/MagicianNotes/logs/desktop.log</string>"
    "<string>--desktop-launch-at-boot=always</string>";

MarkerState Marker(OwnerMarker marker,
                   std::optional<std::string> contents,
                   bool available = true) {
  MarkerState state;
  state.marker = marker;
  state.path = base::FilePath("/fixture/marker");
  state.location_available = available;
  state.contents = std::move(contents);
  return state;
}

std::vector<MarkerState> AllMarkers(std::optional<std::string> contents) {
  std::vector<MarkerState> markers;
  for (OwnerMarker marker : kAllOwnerMarkers) {
    markers.push_back(Marker(marker, contents));
  }
  return markers;
}

TEST(DesktopRetirePlistTest, ReadsProgramArgumentsAndValues) {
  const std::string plist =
      LoginItem("Magican",
                "/Applications/Magican &amp; Co.app/Contents/MacOS/"
                "magician-desktop");
  EXPECT_EQ(PlistStringValue(plist, "Label"), "Magican");
  EXPECT_EQ(PlistStringValue(plist, "Missing"), std::nullopt);
  const std::vector<std::string> args = PlistProgramArguments(plist);
  ASSERT_EQ(args.size(), 1u);
  EXPECT_EQ(args[0],
            "/Applications/Magican & Co.app/Contents/MacOS/magician-desktop");
  EXPECT_TRUE(PlistProgramArguments("<plist></plist>").empty());
}

TEST(DesktopRetirePlistTest, DisabledIgnoresWhitespace) {
  EXPECT_TRUE(PlistDisabled("<key>Disabled</key>\n\t<true/>"));
  EXPECT_FALSE(PlistDisabled("<key>Disabled</key><false/>"));
  EXPECT_FALSE(PlistDisabled(LoginItem("Magican", "/x/magician-desktop")));
}

TEST(DesktopRetirePlistTest, OnlyDesktopsLoginItemMatches) {
  EXPECT_TRUE(IsDesktopLoginItem(LoginItem(
      "Magican", "/Applications/Magican.app/Contents/MacOS/magician-desktop")));
  EXPECT_TRUE(IsDesktopLoginItem(
      LoginItem("Magican",
                "/Users/fixture/Applications/Magican.app/Contents/MacOS/"
                "magician-desktop.bin")));
  // The browser is also "Magican" now: a login item that runs its
  // executable is never Desktop's.
  EXPECT_FALSE(IsDesktopLoginItem(LoginItem(
      "Magican", "/Applications/Magican.app/Contents/MacOS/Magican")));
  EXPECT_FALSE(IsDesktopLoginItem(LoginItem(
      "Other", "/Applications/Magican.app/Contents/MacOS/magician-desktop")));
  EXPECT_FALSE(IsDesktopLoginItem("<plist><dict></dict></plist>"));
}

TEST(DesktopRetirePlistTest, BundleOfExecutable) {
  EXPECT_EQ(BundleOfExecutable(base::FilePath(
                "/Applications/Magican.app/Contents/MacOS/magician-desktop")),
            base::FilePath("/Applications/Magican.app"));
  EXPECT_EQ(
      BundleOfExecutable(base::FilePath("/usr/local/bin/magician-desktop")),
      std::nullopt);
}

TEST(DesktopRetireSupervisionTest, RewriteDropsDesktopFlagsOnly) {
  const std::string plist = Backend(kSupervising);
  EXPECT_TRUE(SupervisesDesktop(plist));
  EXPECT_EQ(SupervisedDesktopBundle(plist),
            base::FilePath("/Applications/Magican.app"));

  const std::optional<std::string> rewritten = WithoutDesktopSupervision(plist);
  ASSERT_TRUE(rewritten);
  EXPECT_FALSE(SupervisesDesktop(*rewritten));
  EXPECT_EQ(
      PlistProgramArguments(*rewritten),
      (std::vector<std::string>{
          "/Users/fixture/.magician/magic-supervisor.bin", "--magician-config",
          "/Users/fixture/MagicianNotes/magician-config.yaml",
          "--desktop-launch-at-boot=always", "--manage-desktop=0"}));
  // Everything outside ProgramArguments is kept byte for byte.
  EXPECT_NE(rewritten->find("<key>MAGICIAN_ROOT_DIR</key><string>/Users/"
                            "fixture/MagicianNotes</string>"),
            std::string::npos);
  EXPECT_TRUE(rewritten->starts_with("<?xml"));
  // Idempotent: nothing left to rewrite.
  EXPECT_EQ(WithoutDesktopSupervision(*rewritten), std::nullopt);
}

TEST(DesktopRetireSupervisionTest, RewriteHandlesEverySpelling) {
  const std::string plist = Backend(
      "<string>/p/magic-supervisor.bin</string>"
      "<string>--manage-desktop</string><string>1</string>"
      "<string>--desktop-app=/Applications/Magican &amp; Co.app</string>"
      "<string>--desktop-log=/l/desktop.log</string>"
      "<string>--manage-desktop=1</string>"
      "<string>--desktop-env</string><string>A=&lt;b&gt;</string>");
  EXPECT_EQ(SupervisedDesktopBundle(plist),
            base::FilePath("/Applications/Magican & Co.app"));
  const std::optional<std::string> rewritten = WithoutDesktopSupervision(plist);
  ASSERT_TRUE(rewritten);
  EXPECT_EQ(
      PlistProgramArguments(*rewritten),
      (std::vector<std::string>{"/p/magic-supervisor.bin", "--desktop-env",
                                "A=<b>", "--manage-desktop=0"}));
  // A kept argument keeps its escaping.
  EXPECT_NE(rewritten->find("<string>A=&lt;b&gt;</string>"), std::string::npos);
}

TEST(DesktopRetireSupervisionTest, SupervisorQuitMarker) {
  EXPECT_EQ(SupervisorQuitMarker(Backend(kSupervising)), std::nullopt);
  EXPECT_EQ(SupervisorQuitMarker(Backend(
                "<string>/p/s.bin</string><string>--desktop-quit-marker="
                "/m/quit</string>")),
            base::FilePath("/m/quit"));
  EXPECT_EQ(
      SupervisorQuitMarker(Backend(
          "<string>/p/s.bin</string><string>--desktop-quit-marker</string>"
          "<string>relative</string>")),
      std::nullopt);
}

TEST(DesktopRetireSupervisionTest, RelaunchGuardOnlyForANonDesktopBundle) {
  Footprint footprint;
  EXPECT_FALSE(RelaunchGuardNeeded(footprint));
  footprint.backend_plist = Backend(kSupervising);
  EXPECT_TRUE(RelaunchGuardNeeded(footprint));
  footprint.supervised_bundle_is_desktop = true;
  EXPECT_FALSE(RelaunchGuardNeeded(footprint));
}

TEST(DesktopRetireSupervisionTest, NothingToRewriteWithoutABundle) {
  const std::string plist = Backend(
      "<string>/p/magic-supervisor.bin</string>"
      "<string>--magician-config</string><string>/c.yaml</string>");
  EXPECT_FALSE(SupervisesDesktop(plist));
  EXPECT_EQ(WithoutDesktopSupervision(plist), std::nullopt);
  EXPECT_EQ(WithoutDesktopSupervision("<plist/>"), std::nullopt);
}

TEST(DesktopRetireLocationTest, RemovableOnlyInApplications) {
  const base::FilePath kHome("/Users/fixture");
  EXPECT_TRUE(
      IsRemovableLocation(base::FilePath("/Applications/Magican.app"), kHome));
  EXPECT_TRUE(IsRemovableLocation(
      base::FilePath("/Applications/Utilities/Magican.app"), kHome));
  EXPECT_TRUE(IsRemovableLocation(
      kHome.Append("Applications").Append("Magican.app"), kHome));
  EXPECT_FALSE(IsRemovableLocation(
      base::FilePath("/Users/fixture/dev/target/release/bundle/macos/"
                     "Magican.app"),
      kHome));
  EXPECT_FALSE(IsRemovableLocation(
      base::FilePath("/Volumes/Magican/Magican.app"), kHome));
  EXPECT_FALSE(IsRemovableLocation(
      base::FilePath("/private/var/folders/x/AppTranslocation/y/d/Magican.app"),
      kHome));
  EXPECT_FALSE(
      IsRemovableLocation(kHome.Append(".Trash").Append("Magican.app"), kHome));
  EXPECT_FALSE(
      IsRemovableLocation(base::FilePath("/Applications/../tmp/M.app"), kHome));
  EXPECT_FALSE(IsRemovableLocation(base::FilePath("/Applications"), kHome));
  // A copy on another drive is installed, not ignored (Fable r1 #5); a
  // read-only disk image is ignored by the file layer (statfs).
  EXPECT_FALSE(
      IsIgnoredLocation(base::FilePath("/Volumes/Magican/Magican.app"), kHome));
  EXPECT_TRUE(IsIgnoredLocation(kHome.Append(".Trash/Magican.app"), kHome));
  EXPECT_TRUE(IsIgnoredLocation(
      base::FilePath("/private/var/folders/x/AppTranslocation/y/d/Magican.app"),
      kHome));
  EXPECT_FALSE(
      IsIgnoredLocation(base::FilePath("/Applications/Magican.app"), kHome));
}

TEST(DesktopRetireLocationTest, DialogPathsCannotForgeLines) {
  EXPECT_EQ(DialogPath(base::FilePath("/Volumes/Data/Magican.app")),
            "/Volumes/Data/Magican.app");
  EXPECT_EQ(DialogPath(base::FilePath("/x/Mag\nican\r\t.app")),
            "/x/Magican.app");
  // U+2028 line separator, U+202E right-to-left override, U+0085.
  EXPECT_EQ(DialogPath(base::FilePath("/x/a\u2028b\u202Ec\u0085d.app")),
            "/x/abcd.app");
  const std::string shown =
      DialogPath(base::FilePath("/" + std::string(300, 'a') + "/M.app"));
  EXPECT_EQ(base::UTF8ToUTF16(shown).size(), kMaxDialogPathChars);
  EXPECT_NE(shown.find("\u2026"), std::string::npos);
  EXPECT_TRUE(shown.ends_with("/M.app"));
}

TEST(DesktopRetireRecordTest, RoundTrips) {
  const base::FilePath kHome("/Users/fixture");
  RetireRecord record;
  record.state = RetireState::kDone;
  record.asked_at = base::Time::FromSecondsSinceUnixEpoch(1'800'000'000);
  record.trashed.push_back({base::FilePath("/Applications/Magican.app"),
                            kHome.Append(".Trash/Magican.app")});
  record.left_in_place.push_back(base::FilePath("/build/Magican.app"));
  record.login_item =
      MovedPlist{kHome.Append("Library/LaunchAgents/Magican.plist"),
                 base::FilePath("/b/Magican.plist.1")};
  record.backend_plist = MovedPlist{base::FilePath("/a/backend.plist"),
                                    base::FilePath("/b/backend.plist.1")};
  record.markers.push_back({OwnerMarker::kHostGateway,
                            base::FilePath("/r/run/host-gateway.owner"),
                            std::nullopt});
  record.markers.push_back({OwnerMarker::kAppsOwner,
                            base::FilePath("/d/app-owners/active-owner"),
                            "desktop\n"});
  record.registered_login_item = true;
  record.login_item_enabled = true;
  record.unverified_reported = {base::FilePath("/build/Magican.app")};
  record.unverified_noticed_at =
      base::Time::FromSecondsSinceUnixEpoch(1'800'000'100);
  record.trashed.push_back(
      {base::FilePath("/Applications/Intended.app"), base::FilePath()});

  const std::optional<RetireRecord> parsed =
      ParseRecord(SerializeRecord(record));
  ASSERT_TRUE(parsed);
  EXPECT_EQ(parsed->state, RetireState::kDone);
  EXPECT_EQ(parsed->asked_at, record.asked_at);
  EXPECT_EQ(parsed->trashed, record.trashed);
  EXPECT_EQ(parsed->left_in_place, record.left_in_place);
  EXPECT_EQ(parsed->login_item, record.login_item);
  EXPECT_EQ(parsed->legacy_agent, std::nullopt);
  EXPECT_EQ(parsed->backend_plist, record.backend_plist);
  EXPECT_EQ(parsed->markers, record.markers);
  EXPECT_TRUE(parsed->registered_login_item);
  EXPECT_TRUE(parsed->login_item_enabled);
  EXPECT_EQ(parsed->unverified_reported, record.unverified_reported);
  EXPECT_EQ(parsed->unverified_noticed_at, record.unverified_noticed_at);
  record.state = RetireState::kRollbackPartial;
  EXPECT_EQ(ParseRecord(SerializeRecord(record))->state,
            RetireState::kRollbackPartial);
}

TEST(DesktopRetireRecordTest, RefusesOtherShapes) {
  EXPECT_EQ(ParseRecord(""), std::nullopt);
  EXPECT_EQ(ParseRecord("[]"), std::nullopt);
  EXPECT_EQ(ParseRecord(R"({"v":2,"state":"done"})"), std::nullopt);
  EXPECT_EQ(ParseRecord(R"({"v":1,"state":"gone"})"), std::nullopt);
  EXPECT_EQ(ParseRecord(R"({"v":1,"state":"done","trashed":[{"from":"rel",)"
                        R"("to":"/t"}]})"),
            std::nullopt);
  EXPECT_EQ(ParseRecord(R"({"v":1,"state":"done","markers":[{"marker":"x",)"
                        R"("path":"/m"}]})"),
            std::nullopt);
  EXPECT_TRUE(ParseRecord(R"({"v":1,"state":"declined"})"));
}

TEST(DesktopRetirePlanTest, FreshInstallWritesMarkersSilently) {
  Footprint footprint;
  footprint.markers = AllMarkers(std::nullopt);
  footprint.markers[1].location_available = false;  // No runtime root yet.
  const RetirePlan plan = PlanRetirement(footprint);
  EXPECT_FALSE(plan.needs_consent);
  EXPECT_EQ(plan.steps, std::vector<Step>{Step::kWriteOwnerMarkers});
  EXPECT_EQ(plan.markers_to_write,
            (std::vector<OwnerMarker>{OwnerMarker::kRuntimeLifecycle,
                                      OwnerMarker::kEdgeClient,
                                      OwnerMarker::kAppsOwner}));
  EXPECT_FALSE(plan.Has(Step::kRestartBrowser));
}

TEST(DesktopRetirePlanTest, NothingWhenAlreadyHandedOver) {
  Footprint footprint;
  footprint.markers = AllMarkers("browser\n");
  EXPECT_TRUE(PlanRetirement(footprint).empty());
  footprint.markers = AllMarkers("  browser \r\n");
  EXPECT_TRUE(PlanRetirement(footprint).empty());
}

TEST(DesktopRetirePlanTest, RunningInstalledDesktopIsFullyRetiredWithConsent) {
  Footprint footprint;
  footprint.running = true;
  footprint.bundles = {{base::FilePath("/Applications/Magican.app"), true}};
  footprint.login_item_plist = LoginItem(
      "Magican", "/Applications/Magican.app/Contents/MacOS/magician-desktop");
  footprint.backend_plist = Backend(kSupervising);
  footprint.markers = AllMarkers(std::nullopt);

  const RetirePlan plan = PlanRetirement(footprint);
  EXPECT_TRUE(plan.needs_consent);
  EXPECT_EQ(
      plan.steps,
      (std::vector<Step>{Step::kWriteQuitMarker, Step::kQuitDesktop,
                         Step::kUnloadLoginItem, Step::kStopSupervisingDesktop,
                         Step::kTrashBundles, Step::kWriteOwnerMarkers,
                         Step::kRegisterLoginItem, Step::kRestartBrowser}));
  EXPECT_EQ(
      plan.bundles_to_trash,
      std::vector<base::FilePath>{base::FilePath("/Applications/Magican.app")});
}

TEST(DesktopRetirePlanTest, DmgReplacedBundleLeavesOnlyAgents) {
  // A DMG drag replaced /Applications/Magican.app with the browser: no
  // Desktop bundle is found, but its login item and supervision remain.
  Footprint footprint;
  footprint.login_item_plist = LoginItem(
      "Magican", "/Applications/Magican.app/Contents/MacOS/magician-desktop");
  footprint.backend_plist = Backend(kSupervising);
  footprint.markers = AllMarkers(std::nullopt);

  const RetirePlan plan = PlanRetirement(footprint);
  EXPECT_TRUE(plan.needs_consent);
  EXPECT_FALSE(plan.Has(Step::kQuitDesktop));
  EXPECT_FALSE(plan.Has(Step::kTrashBundles));
  EXPECT_TRUE(plan.Has(Step::kWriteQuitMarker));
  EXPECT_TRUE(plan.Has(Step::kUnloadLoginItem));
  EXPECT_TRUE(plan.Has(Step::kStopSupervisingDesktop));
  EXPECT_TRUE(plan.Has(Step::kWriteOwnerMarkers));
  const ConsentContent content =
      ConsentContentFor(plan, /*desktop_running=*/false);
  EXPECT_EQ(content.lines,
            (std::vector<ConsentLine>{
                ConsentLine::kLeftovers, ConsentLine::kLoginItemReplaced,
                ConsentLine::kServiceRestart, ConsentLine::kBrowserRestart,
                ConsentLine::kPermissions}));
  EXPECT_TRUE(content.left_in_place.empty());
}

TEST(DesktopRetirePlanTest, ConsentForARunningInstalledDesktop) {
  RetirePlan plan;
  plan.needs_consent = true;
  plan.steps = {Step::kQuitDesktop, Step::kTrashBundles};
  plan.bundles_to_trash = {base::FilePath("/Applications/Magican.app")};
  EXPECT_EQ(ConsentContentFor(plan, /*desktop_running=*/true).lines,
            (std::vector<ConsentLine>{ConsentLine::kQuitAndTrash,
                                      ConsentLine::kPermissions}));
  EXPECT_EQ(ConsentContentFor(plan, /*desktop_running=*/false).lines.front(),
            ConsentLine::kTrash);
  plan.bundles_to_trash.clear();
  EXPECT_EQ(ConsentContentFor(plan, /*desktop_running=*/true).lines.front(),
            ConsentLine::kQuit);
}

TEST(DesktopRetirePlanTest, DisabledLoginItemIsNotCarriedOver) {
  Footprint footprint;
  std::string plist = LoginItem(
      "Magican", "/Applications/Magican.app/Contents/MacOS/magician-desktop");
  plist.insert(plist.find("</dict>"), "<key>Disabled</key><true/>");
  footprint.login_item_plist = plist;
  const RetirePlan plan = PlanRetirement(footprint);
  EXPECT_TRUE(plan.Has(Step::kUnloadLoginItem));
  EXPECT_FALSE(plan.Has(Step::kRegisterLoginItem));
}

TEST(DesktopRetirePlanTest, CopiesOutsideApplicationsAreReportedOnce) {
  const base::FilePath build("/Users/fixture/dev/target/Magican.app");
  Footprint footprint;
  footprint.bundles = {{build, false}};
  RetirePlan plan = PlanRetirement(footprint);
  EXPECT_TRUE(plan.needs_consent);
  EXPECT_TRUE(plan.bundles_to_trash.empty());
  EXPECT_EQ(plan.bundles_left_in_place, std::vector<base::FilePath>{build});
  ConsentContent content = ConsentContentFor(plan, false);
  EXPECT_EQ(content.lines.back(), ConsentLine::kLeftInPlace);
  EXPECT_EQ(content.left_in_place, std::vector<std::string>{build.value()});
  EXPECT_FALSE(std::ranges::contains(content.lines, ConsentLine::kLeftovers))
      << "a copy that stays is never called replaced";
  EXPECT_FALSE(content.more_left_in_place);
  for (int i = 0; i < 4; ++i) {
    plan.bundles_left_in_place.push_back(build);
  }
  content = ConsentContentFor(plan, false);
  EXPECT_EQ(content.left_in_place.size(), kMaxListedCopies);
  EXPECT_TRUE(content.more_left_in_place);

  RetireRecord record;
  record.state = RetireState::kDone;
  record.left_in_place = {build};
  footprint.record = record;
  footprint.markers = AllMarkers(std::nullopt);
  EXPECT_FALSE(DesktopPresent(footprint));
  plan = PlanRetirement(footprint);
  EXPECT_FALSE(plan.needs_consent);
  EXPECT_EQ(plan.steps, std::vector<Step>{Step::kWriteOwnerMarkers});
}

TEST(DesktopRetirePlanTest, AskRules) {
  const base::Time now = base::Time::FromSecondsSinceUnixEpoch(1'800'000'000);
  EXPECT_EQ(ShouldAsk(std::nullopt, now), PromptDecision::kAsk);
  RetireRecord record;
  record.state = RetireState::kDeclined;
  record.asked_at = now - base::Hours(1);
  EXPECT_EQ(ShouldAsk(record, now), PromptDecision::kWait);
  record.asked_at = now - kAskAgainAfter;
  EXPECT_EQ(ShouldAsk(record, now), PromptDecision::kAsk);
  record.asked_at = now + base::Hours(1);  // Clock set back.
  EXPECT_EQ(ShouldAsk(record, now), PromptDecision::kWait);
  record.state = RetireState::kRolledBack;
  EXPECT_EQ(ShouldAsk(record, now), PromptDecision::kNever);
  record.state = RetireState::kDone;
  EXPECT_EQ(ShouldAsk(record, now), PromptDecision::kAsk);
}

TEST(DesktopRetirePlanTest, RollbackUndoesWhatWasRecorded) {
  RetireRecord record;
  record.state = RetireState::kDone;
  EXPECT_TRUE(PlanRollback(record).empty());
  record.trashed.push_back({base::FilePath("/Applications/Magican.app"),
                            base::FilePath("/t/M.app")});
  record.login_item = MovedPlist{base::FilePath("/l"), base::FilePath("/b")};
  record.backend_plist = MovedPlist{base::FilePath("/p"), base::FilePath("/q")};
  record.markers.push_back(
      {OwnerMarker::kRuntimeLifecycle, base::FilePath("/m"), std::nullopt});
  record.registered_login_item = true;
  // Markers first, the backend last (Fable r1 #1).
  EXPECT_EQ(
      PlanRollback(record),
      (std::vector<RollbackStep>{
          RollbackStep::kRestoreMarkers, RollbackStep::kPutBackBundles,
          RollbackStep::kRestoreLoginItem, RollbackStep::kUnregisterLoginItem,
          RollbackStep::kRestoreBackendPlist, RollbackStep::kRestartBrowser}));
  record.state = RetireState::kRollbackPartial;
  EXPECT_FALSE(PlanRollback(record).empty()) << "a partial rollback resumes";
  record.state = RetireState::kRolledBack;
  EXPECT_TRUE(PlanRollback(record).empty());
}

TEST(DesktopRetirePlanTest, ARollbackSuppressesEverything) {
  Footprint footprint;
  footprint.markers = AllMarkers(std::nullopt);
  footprint.backend_plist = Backend(kSupervising);
  for (RetireState state :
       {RetireState::kRolledBack, RetireState::kRollbackPartial}) {
    RetireRecord record;
    record.state = state;
    footprint.record = record;
    EXPECT_TRUE(FlowSuppressed(footprint.record));
    EXPECT_TRUE(PlanRetirement(footprint).empty());
    EXPECT_FALSE(RelaunchGuardNeeded(footprint));
    EXPECT_EQ(ShouldAsk(footprint.record, base::Time::Now()),
              PromptDecision::kNever);
  }
}

TEST(DesktopRetirePlanTest, UnverifiedCopiesAreNamedOnceAndHandedOver) {
  const base::FilePath copy("/Users/fixture/dev/Magican.app");
  Footprint footprint;
  footprint.markers = AllMarkers(std::nullopt);
  footprint.unverified_bundles = {copy};
  footprint.unverified_present = true;
  footprint.collected_at = base::Time::FromSecondsSinceUnixEpoch(1'800'000'000);
  EXPECT_FALSE(DesktopPresent(footprint)) << "no consent dialog for it";
  EXPECT_EQ(
      PlanRetirement(footprint).steps,
      (std::vector<Step>{Step::kWriteOwnerMarkers, Step::kReportUnverified}));

  RetireRecord record;
  record.state = RetireState::kDone;
  record.unverified_reported = {copy};
  footprint.record = record;
  EXPECT_EQ(PlanRetirement(footprint).steps,
            std::vector<Step>{Step::kWriteOwnerMarkers});

  // Running: the markers wait; noticed at most once per kAskAgainAfter.
  footprint.unverified_running = true;
  EXPECT_EQ(PlanRetirement(footprint).steps,
            std::vector<Step>{Step::kReportUnverified});
  record.unverified_noticed_at = footprint.collected_at - base::Hours(1);
  footprint.record = record;
  EXPECT_TRUE(PlanRetirement(footprint).empty());
  record.unverified_noticed_at = footprint.collected_at - kAskAgainAfter;
  footprint.record = record;
  EXPECT_EQ(PlanRetirement(footprint).steps,
            std::vector<Step>{Step::kReportUnverified});
}

TEST(DesktopRetirePlanTest, NeverReplacedWhileAnUnverifiedCopyExists) {
  Footprint footprint;
  footprint.login_item_plist = LoginItem(
      "Magican", "/Applications/Magican.app/Contents/MacOS/magician-desktop");
  footprint.unverified_bundles = {base::FilePath("/Applications/Magican.app")};
  footprint.unverified_present = true;
  const RetirePlan plan = PlanRetirement(footprint);
  ASSERT_TRUE(plan.needs_consent);
  EXPECT_TRUE(plan.desktop_bundle_found);
  EXPECT_TRUE(plan.bundles_to_trash.empty()) << "never moved";
  const ConsentContent content = ConsentContentFor(plan, false);
  EXPECT_FALSE(std::ranges::contains(content.lines, ConsentLine::kLeftovers));
  EXPECT_EQ(content.lines.back(), ConsentLine::kUnverifiedCopies);
  EXPECT_EQ(content.unverified,
            std::vector<std::string>{"/Applications/Magican.app"});
}

TEST(DesktopRetirePlanTest, HiddenLoginItemNeverRegistersTheService) {
  const HiddenLoginItem idle = PlanHiddenLoginItem(false);
  EXPECT_TRUE(idle.install_hidden);
  EXPECT_FALSE(idle.unregister_service);
  EXPECT_FALSE(idle.call_register);

  const HiddenLoginItem enabled = PlanHiddenLoginItem(true);
  EXPECT_TRUE(enabled.install_hidden);
  EXPECT_TRUE(enabled.unregister_service);
  EXPECT_FALSE(enabled.call_register);

  EXPECT_FALSE(RemoveServiceAfterHiddenInstall(enabled, false));
  EXPECT_TRUE(RemoveServiceAfterHiddenInstall(enabled, true));
  EXPECT_FALSE(RemoveServiceAfterHiddenInstall(idle, true));
  EXPECT_FALSE(RemoveServiceAfterHiddenInstall(idle, false));
}

}  // namespace
}  // namespace magican::desktop_retire
