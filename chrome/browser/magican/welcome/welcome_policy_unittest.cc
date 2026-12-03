// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_policy.h"

#include "base/command_line.h"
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

TEST(WelcomePolicyTest, FirstRunArmsOneNewDesktopTab) {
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
  EXPECT_TRUE(ConsumeNewDesktopLite(profile));
  EXPECT_FALSE(ConsumeNewDesktopLite(profile));
  policy.Prepare(profile, ordinary, /*is_first_run=*/true);
  EXPECT_FALSE(ConsumeNewDesktopLite(profile));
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
