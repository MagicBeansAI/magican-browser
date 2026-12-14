// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_policy.h"

#include <optional>

#include "base/command_line.h"
#include "chrome/browser/magican/import/import_constants.h"
#include "chrome/browser/magican/setup/setup_constants.h"
#include "chrome/common/chrome_switches.h"
#include "components/prefs/testing_pref_service.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::welcome {
namespace {

TEST(WelcomePolicyTest, SafariRelaunchContinuationBelongsToOneProfile) {
  TestingPrefServiceSimple source;
  TestingPrefServiceSimple other;
  RegisterWelcomePrefs(*source.registry());
  RegisterWelcomePrefs(*other.registry());

  SetPendingWelcomeImportRelaunch(source, true);
  EXPECT_TRUE(HasPendingWelcomeImportRelaunch(source));
  EXPECT_FALSE(HasPendingWelcomeImportRelaunch(other));

  SetPendingWelcomeImportRelaunch(source, false);
  EXPECT_FALSE(HasPendingWelcomeImportRelaunch(source));
  EXPECT_FALSE(HasPendingWelcomeImportRelaunch(other));
}

TEST(WelcomePolicyTest, ForwardedLaunchControlsPendingWelcome) {
  TestingPrefServiceSimple first_profile;
  TestingPrefServiceSimple other_profile;
  RegisterWelcomePrefs(*first_profile.registry());
  RegisterWelcomePrefs(*other_profile.registry());
  FirstRunWelcomePolicy policy;
  base::CommandLine background(base::CommandLine::NO_PROGRAM);
  background.AppendSwitch(switches::kNoStartupWindow);
  policy.Prepare(first_profile, background, /*is_first_run=*/true);

  base::CommandLine suppressed(base::CommandLine::NO_PROGRAM);
  suppressed.AppendSwitch(switches::kNoFirstRun);
  EXPECT_FALSE(policy.ShouldShow(first_profile, suppressed));
  EXPECT_FALSE(policy.HandlesFirstRun(first_profile, suppressed));

  base::CommandLine foreground(base::CommandLine::NO_PROGRAM);
  EXPECT_FALSE(policy.ShouldShow(other_profile, foreground));
  EXPECT_TRUE(policy.ShouldShow(first_profile, foreground));
  policy.MarkShown(first_profile, foreground);

  policy.Prepare(first_profile, foreground, /*is_first_run=*/true);
  EXPECT_FALSE(policy.ShouldShow(first_profile, foreground));
  EXPECT_TRUE(policy.HandlesFirstRun(first_profile, foreground));
}

TEST(WelcomePolicyTest, BrandUpdateWaitsForVisibleAcknowledgement) {
  TestingPrefServiceSimple profile;
  RegisterWelcomePrefs(*profile.registry());
  PrepareBrandUpdate(profile, "1.0.0.0", "build-a");
  EXPECT_FALSE(HasPendingBrandUpdate(profile));
  PrepareBrandUpdate(profile, "1.0.0.0", "build-a");
  EXPECT_FALSE(HasPendingBrandUpdate(profile));
  PrepareBrandUpdate(profile, "2.0.0.0", "build-b");
  EXPECT_TRUE(HasPendingBrandUpdate(profile));
  PrepareBrandUpdate(profile, "2.0.0.0", "build-b");
  EXPECT_TRUE(HasPendingBrandUpdate(profile));
  CompleteBrandUpdate(profile);
  EXPECT_FALSE(HasPendingBrandUpdate(profile));
  PrepareBrandUpdate(profile, "2.0.0.0", "build-b");
  EXPECT_FALSE(HasPendingBrandUpdate(profile));
  PrepareBrandUpdate(profile, "3.0.0.0", "build-c");
  EXPECT_TRUE(HasPendingBrandUpdate(profile));
  PrepareBrandUpdate(profile, "2.0.0.0", "build-b");
  EXPECT_FALSE(HasPendingBrandUpdate(profile));
}

TEST(WelcomePolicyTest, BrandUpdateDetectsNewBuildAtSameVersion) {
  TestingPrefServiceSimple profile;
  RegisterWelcomePrefs(*profile.registry());

  PrepareBrandUpdate(profile, "1.0.0.0", "build-a");
  EXPECT_FALSE(HasPendingBrandUpdate(profile));

  PrepareBrandUpdate(profile, "1.0.0.0", "build-b");
  EXPECT_TRUE(HasPendingBrandUpdate(profile));
  PrepareBrandUpdate(profile, "1.0.0.0", "build-b");
  EXPECT_TRUE(HasPendingBrandUpdate(profile));

  CompleteBrandUpdate(profile);
  EXPECT_FALSE(HasPendingBrandUpdate(profile));
  PrepareBrandUpdate(profile, "1.0.0.0", "build-b");
  EXPECT_FALSE(HasPendingBrandUpdate(profile));
}

TEST(WelcomePolicyTest, SameVersionPendingBuildTracksRunningRevision) {
  TestingPrefServiceSimple rolled_back;
  RegisterWelcomePrefs(*rolled_back.registry());
  PrepareBrandUpdate(rolled_back, "1.0.0.0", "build-a");
  PrepareBrandUpdate(rolled_back, "1.0.0.0", "build-b");
  EXPECT_TRUE(HasPendingBrandUpdate(rolled_back));
  PrepareBrandUpdate(rolled_back, "1.0.0.0", "build-a");
  EXPECT_FALSE(HasPendingBrandUpdate(rolled_back));

  TestingPrefServiceSimple advanced;
  RegisterWelcomePrefs(*advanced.registry());
  PrepareBrandUpdate(advanced, "1.0.0.0", "build-a");
  PrepareBrandUpdate(advanced, "1.0.0.0", "build-b");
  PrepareBrandUpdate(advanced, "1.0.0.0", "build-c");
  EXPECT_TRUE(HasPendingBrandUpdate(advanced));
  CompleteBrandUpdate(advanced);
  EXPECT_FALSE(HasPendingBrandUpdate(advanced));
  PrepareBrandUpdate(advanced, "1.0.0.0", "build-c");
  EXPECT_FALSE(HasPendingBrandUpdate(advanced));
}

TEST(WelcomePolicyTest, UnknownRunningBuildCannotAcknowledgePendingRevision) {
  TestingPrefServiceSimple same_version;
  RegisterWelcomePrefs(*same_version.registry());
  PrepareBrandUpdate(same_version, "1.0.0.0", "build-a");
  PrepareBrandUpdate(same_version, "1.0.0.0", "build-b");
  PrepareBrandUpdate(same_version, "1.0.0.0", "");
  EXPECT_FALSE(HasPendingBrandUpdate(same_version));
  PrepareBrandUpdate(same_version, "1.0.0.0", "build-c");
  EXPECT_TRUE(HasPendingBrandUpdate(same_version));
  CompleteBrandUpdate(same_version);
  PrepareBrandUpdate(same_version, "1.0.0.0", "build-c");
  EXPECT_FALSE(HasPendingBrandUpdate(same_version));

  TestingPrefServiceSimple version_change;
  RegisterWelcomePrefs(*version_change.registry());
  PrepareBrandUpdate(version_change, "1.0.0.0", "build-a");
  PrepareBrandUpdate(version_change, "2.0.0.0", "");
  EXPECT_TRUE(HasPendingBrandUpdate(version_change));
  CompleteBrandUpdate(version_change);
  PrepareBrandUpdate(version_change, "2.0.0.0", "build-c");
  EXPECT_FALSE(HasPendingBrandUpdate(version_change));

  TestingPrefServiceSimple rollback;
  RegisterWelcomePrefs(*rollback.registry());
  PrepareBrandUpdate(rollback, "2.0.0.0", "build-b");
  PrepareBrandUpdate(rollback, "1.0.0.0", "");
  EXPECT_FALSE(HasPendingBrandUpdate(rollback));
  PrepareBrandUpdate(rollback, "1.0.0.0", "build-c");
  EXPECT_FALSE(HasPendingBrandUpdate(rollback));
}

TEST(WelcomePolicyTest, BrandUpdateSeedsMissingBuildWithoutReplay) {
  TestingPrefServiceSimple profile;
  RegisterWelcomePrefs(*profile.registry());
  PrepareBrandUpdate(profile, "1.0.0.0", "");
  EXPECT_FALSE(HasPendingBrandUpdate(profile));

  PrepareBrandUpdate(profile, "1.0.0.0", "build-a");
  EXPECT_FALSE(HasPendingBrandUpdate(profile));
}

TEST(WelcomePolicyTest, ExplicitForceReopensShownProfileOncePerProcess) {
  TestingPrefServiceSimple profile;
  RegisterWelcomePrefs(*profile.registry());
  FirstRunWelcomePolicy policy;
  base::CommandLine ordinary(base::CommandLine::NO_PROGRAM);
  policy.Prepare(profile, ordinary, /*is_first_run=*/true);
  policy.MarkShown(profile, ordinary);
  EXPECT_FALSE(policy.ShouldShow(profile, ordinary));

  base::CommandLine forced(base::CommandLine::NO_PROGRAM);
  forced.AppendSwitch(switches::kForceFirstRun);
  base::CommandLine suppressed(forced);
  suppressed.AppendSwitch(switches::kNoFirstRun);
  EXPECT_FALSE(policy.ShouldShow(profile, suppressed));
  EXPECT_TRUE(policy.ShouldShow(profile, forced));
  policy.MarkShown(profile, forced);
  EXPECT_FALSE(policy.ShouldShow(profile, forced));
  EXPECT_TRUE(policy.HandlesFirstRun(profile, forced));

  FirstRunWelcomePolicy next_process;
  EXPECT_FALSE(next_process.ShouldShow(profile, ordinary));
  EXPECT_TRUE(next_process.ShouldShow(profile, forced));
}

TEST(WelcomePolicyTest, FirstRunArmsOneFeedHandoffForFinish) {
  TestingPrefServiceSimple profile;
  RegisterWelcomePrefs(*profile.registry());
  FirstRunWelcomePolicy policy;
  base::CommandLine ordinary(base::CommandLine::NO_PROGRAM);
  EXPECT_FALSE(ConsumeNewDesktopLite(profile));
  policy.Prepare(profile, ordinary, /*is_first_run=*/false);
  EXPECT_FALSE(ConsumeNewDesktopLite(profile));

  base::CommandLine suppressed(base::CommandLine::NO_PROGRAM);
  suppressed.AppendSwitch(switches::kNoFirstRun);
  policy.Prepare(profile, suppressed, /*is_first_run=*/true);
  EXPECT_FALSE(ConsumeNewDesktopLite(profile));

  policy.Prepare(profile, ordinary, /*is_first_run=*/true);
  EXPECT_EQ(PendingFirstDaysFeed(profile),
            GURL("magican://feed?new-desktop=1#import-browser"));
  EXPECT_TRUE(PendingFirstDaysFeed(profile));
  EXPECT_TRUE(ConsumeNewDesktopLite(profile));
  EXPECT_FALSE(PendingFirstDaysFeed(profile));
  EXPECT_FALSE(ConsumeNewDesktopLite(profile));
  policy.Prepare(profile, ordinary, /*is_first_run=*/true);
  EXPECT_FALSE(ConsumeNewDesktopLite(profile));
}

TEST(WelcomePolicyTest, PackagedWelcomeAdmitsTheChecklistWithoutClosing) {
  const GURL harness("http://127.0.0.1:3002/settings#harness-auth");

  const std::optional<WelcomeBrowserLink> checklist =
      AdmittedWelcomeBrowserLink(GURL(magican::setup::kSetupUrl), harness);
  ASSERT_TRUE(checklist.has_value());
  EXPECT_EQ(checklist->destination, GURL(magican::setup::kSetupUrl));
  EXPECT_FALSE(checklist->closes_welcome);

  const std::optional<WelcomeBrowserLink> browse =
      AdmittedWelcomeBrowserLink(GURL("chrome://newtab/"), harness);
  ASSERT_TRUE(browse.has_value());
  EXPECT_EQ(browse->destination, GURL("chrome://newtab/"));
  EXPECT_TRUE(browse->closes_welcome);
  EXPECT_FALSE(browse->destination.has_ref());

  const auto browse_with_resume = AdmittedWelcomeBrowserLink(
      GURL("chrome://newtab/#setup-running"), harness);
  ASSERT_TRUE(browse_with_resume.has_value());
  EXPECT_EQ(browse_with_resume->destination,
            GURL("chrome://newtab/#setup-running"));
  EXPECT_TRUE(browse_with_resume->closes_welcome);

  const std::optional<WelcomeBrowserLink> finish =
      AdmittedWelcomeBrowserLink(GURL("chrome://newtab/#import-browser"),
                                 harness);
  ASSERT_TRUE(finish.has_value());
  EXPECT_EQ(finish->destination, GURL("chrome://newtab/#import-browser"));
  EXPECT_EQ(finish->destination.ref(), "import-browser");
  EXPECT_TRUE(finish->closes_welcome);

  const std::optional<WelcomeBrowserLink> harness_alias =
      AdmittedWelcomeBrowserLink(GURL("magican://settings#harness-auth"),
                                 harness);
  ASSERT_TRUE(harness_alias.has_value());
  EXPECT_EQ(harness_alias->destination, harness);
  EXPECT_FALSE(harness_alias->closes_welcome);

  const std::optional<WelcomeBrowserLink> harness_page =
      AdmittedWelcomeBrowserLink(harness, harness);
  ASSERT_TRUE(harness_page.has_value());
  EXPECT_EQ(harness_page->destination, harness);
  EXPECT_FALSE(harness_page->closes_welcome);

  const GURL import = browser_import::ImportFromWelcomeUrl();
  for (const GURL& alias : {GURL("magican://import/#from-welcome"),
                            GURL(browser_import::kImportUrl),
                            GURL("magican://import"), GURL("magican://import/"),
                            import}) {
    const std::optional<WelcomeBrowserLink> admitted =
        AdmittedWelcomeBrowserLink(alias, harness);
    ASSERT_TRUE(admitted.has_value()) << alias;
    EXPECT_EQ(admitted->destination, import) << alias;
    EXPECT_FALSE(admitted->closes_welcome) << alias;
  }

  for (const GURL& rejected :
       {GURL("chrome://magican-setup/other"),
        GURL("chrome://magican-setup/?q=1"),
        GURL("chrome://magican-setup/#runtime"),
        GURL(magican::setup::kRunSetupUrl),
        GURL(magican::setup::kConnectSetupUrl),
        GURL(magican::setup::kSetupAlias), GURL("chrome://settings/"),
        GURL("https://example.test/"), GURL("javascript:alert(1)"),
        GURL("chrome://newtab/other"),
        GURL("chrome://newtab/#"),
        GURL("chrome://newtab/#import-browser#extra"),
        GURL("chrome://newtab/#other"),
        GURL("chrome://newtab/#import-browser-extra"),
        GURL("chrome://newtab/#Import-browser"),
        GURL("chrome://newtab/#setup-running-extra"),
        GURL("chrome://newtab/?q=1#setup-running"),
        GURL("chrome://newtab/?q=1"),
        GURL("chrome://newtab/?q=1#import-browser"),
        browser_import::SafariImportFromWelcomeUrl(),
        GURL("magican://import/#other"),
        GURL("http://127.0.0.1:3002/settings"),
        GURL("magican://settings#other"),
        GURL("chrome://magican-setup.evil/")}) {
    EXPECT_FALSE(AdmittedWelcomeBrowserLink(rejected, harness).has_value())
        << rejected;
  }
  EXPECT_FALSE(AdmittedWelcomeBrowserLink(GURL(), harness).has_value());
  EXPECT_FALSE(
      AdmittedWelcomeBrowserLink(GURL("magican://settings#harness-auth"),
                                 GURL())
          .has_value());
}

TEST(WelcomePolicyTest, PreviewExcludesCurrentLiveOrigin) {
  const GURL live_ui("http://127.0.0.1:3002");
  EXPECT_FALSE(IsIsolatedWelcomePreviewUrl(
      GURL("http://127.0.0.1:3002/welcome"), live_ui));
  EXPECT_TRUE(IsIsolatedWelcomePreviewUrl(GURL("http://127.0.0.1:5173/welcome"),
                                          live_ui));
  EXPECT_FALSE(IsIsolatedWelcomePreviewUrl(
      GURL("http://localhost:5173/welcome"), GURL("http://localhost:5173")));
  EXPECT_FALSE(IsIsolatedWelcomePreviewUrl(
      GURL("http://login@localhost:5173/welcome"), live_ui));
  EXPECT_FALSE(IsIsolatedWelcomePreviewUrl(GURL("https://example.test/welcome"),
                                           live_ui));
}

}  // namespace
}  // namespace magican::welcome
