// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_policy.h"

#include "components/prefs/testing_pref_service.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::welcome {
namespace {

TEST(WelcomePolicyTest, FirstRunRemainsPendingUntilShown) {
  TestingPrefServiceSimple first_profile;
  TestingPrefServiceSimple other_profile;
  RegisterWelcomePrefs(*first_profile.registry());
  RegisterWelcomePrefs(*other_profile.registry());
  EXPECT_FALSE(HasPendingWelcome(first_profile));

  // Background startup records the first-run decision without showing Welcome.
  QueueFirstRunWelcome(first_profile);
  EXPECT_TRUE(HasPendingWelcome(first_profile));
  EXPECT_FALSE(HasPendingWelcome(other_profile));

  // After a real window has shown Welcome, the cached first-run result cannot
  // schedule it again in that process.
  MarkWelcomeShown(first_profile);
  QueueFirstRunWelcome(first_profile);
  EXPECT_FALSE(HasPendingWelcome(first_profile));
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
