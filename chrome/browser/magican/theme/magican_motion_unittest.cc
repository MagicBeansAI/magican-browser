// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/theme/magican_motion.h"

#include <string_view>

#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::motion {
namespace {

TEST(MagicanMotionTest, V02DurationsMatchTheDesignTable) {
  EXPECT_EQ(kDurPress, base::Milliseconds(110));
  EXPECT_EQ(kDurQuick, base::Milliseconds(180));
  EXPECT_EQ(kDurBase, base::Milliseconds(320));
  EXPECT_EQ(kDurHandoff, base::Milliseconds(350));
  EXPECT_EQ(kDurSlow, base::Milliseconds(560));
  EXPECT_EQ(kDurReward, base::Milliseconds(1100));
  EXPECT_EQ(kDurLaunch, base::Milliseconds(1000));
  EXPECT_EQ(kDurIntro, base::Milliseconds(2400));
  EXPECT_EQ(kDurBreathe, base::Milliseconds(2400));
  EXPECT_EQ(kDurBlinkGap, base::Milliseconds(3600));
  EXPECT_EQ(kDurHalo, base::Milliseconds(1600));
  EXPECT_EQ(kDurThink, base::Milliseconds(1200));
  EXPECT_EQ(kDurDrift, base::Milliseconds(24000));
  EXPECT_EQ(kStagger, base::Milliseconds(80));
  EXPECT_EQ(kStaggerTight, base::Milliseconds(40));
  EXPECT_EQ(kDelayThink, base::Milliseconds(300));
  EXPECT_EQ(kDeadlineAck, base::Milliseconds(100));
  EXPECT_EQ(kDeadlineReact, base::Milliseconds(1000));
  EXPECT_EQ(kDeadlineNarrate, base::Milliseconds(10000));
  EXPECT_EQ(kRise, 18);
  EXPECT_EQ(kRisePremium, 8);
  EXPECT_EQ(kMaxFlashHz, 3);
  EXPECT_EQ(kMaxFlourishes, 3);
  EXPECT_EQ(kMaxMoments, 2);
  EXPECT_EQ(kMaxAmbientLayers, 1);
  EXPECT_EQ(kMinFlashPeriod, base::Seconds(1) / kMaxFlashHz);
}

TEST(MagicanMotionTest, PanelAssemblyUsesMaterialSpacingAndStillSettles) {
  EXPECT_EQ(PanelAssemblyDelay(Level::kFull, /*premium=*/false), kStagger);
  EXPECT_EQ(PanelAssemblyDelay(Level::kCalm, /*premium=*/false), kStagger);
  EXPECT_EQ(PanelAssemblyDelay(Level::kFull, /*premium=*/true),
            kStaggerTight);
  EXPECT_EQ(PanelAssemblyDelay(Level::kCalm, /*premium=*/true),
            kStaggerTight);
  EXPECT_TRUE(PanelAssemblyDelay(Level::kStill, /*premium=*/false).is_zero());
  EXPECT_TRUE(PanelAssemblyDelay(Level::kStill, /*premium=*/true).is_zero());
}

TEST(MagicanMotionTest, SpringsMatchTheDesignTable) {
  EXPECT_DOUBLE_EQ(kSpringJelly.zeta, 0.42);
  EXPECT_EQ(kSpringJelly.response_ms, 280);
  EXPECT_DOUBLE_EQ(kSpringGentle.zeta, 0.83);
  EXPECT_EQ(kSpringGentle.response_ms, 194);
  EXPECT_DOUBLE_EQ(kSpringBouncy.zeta, 0.56);
  EXPECT_EQ(kSpringBouncy.response_ms, 242);
}

TEST(MagicanMotionTest, SpringJellySamplesTheLinearStops) {
  EXPECT_DOUBLE_EQ(SpringJelly(0.0), 0.0);
  EXPECT_DOUBLE_EQ(SpringJelly(0.06), 0.32);
  EXPECT_NEAR(SpringJelly(0.10), 0.62, 1e-12);
  EXPECT_DOUBLE_EQ(SpringJelly(0.22), 1.18);
  EXPECT_DOUBLE_EQ(SpringJelly(1.0), 1.0);
  EXPECT_DOUBLE_EQ(SpringJelly(-0.2), 0.0);
  EXPECT_DOUBLE_EQ(SpringJelly(1.4), 1.0);
}

TEST(MagicanMotionTest, CalmAndStillSettleWhileFullUsesJelly) {
  EXPECT_DOUBLE_EQ(PlayfulCurve(Level::kFull, 0.22), 1.18);
  EXPECT_DOUBLE_EQ(PlayfulCurve(Level::kCalm, 0.4), EaseSettle(0.4));
  EXPECT_DOUBLE_EQ(PlayfulCurve(Level::kStill, 0.4), EaseSettle(0.4));
}

TEST(MagicanMotionTest, SavedLevelBeatsSystemStill) {
  EXPECT_EQ(ResolveLevel("full", false, true), Level::kFull);
  EXPECT_EQ(ResolveLevel("calm", false, true), Level::kCalm);
  EXPECT_EQ(ResolveLevel("still", false, false), Level::kStill);
  EXPECT_EQ(std::string_view(LevelName(Level::kFull)), "full");
  EXPECT_EQ(std::string_view(LevelName(Level::kCalm)), "calm");
  EXPECT_EQ(std::string_view(LevelName(Level::kStill)), "still");
}

TEST(MagicanMotionTest, DefaultPrefYieldsToSystemStill) {
  EXPECT_EQ(ResolveLevel("full", true, true), Level::kStill);
  EXPECT_EQ(ResolveLevel("full", true, false), Level::kFull);
  EXPECT_EQ(ResolveLevel("", true, false), Level::kFull);
  EXPECT_EQ(ResolveLevel("snappy", false, true), Level::kStill);
  EXPECT_EQ(ResolveLevel("snappy", false, false), Level::kFull);
}

TEST(MagicanMotionTest, MotionLevelForReadsTheSavedPref) {
  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterStringPref(theme::kThemeMotionPref, "full");
  EXPECT_EQ(MotionLevelFor(&prefs), ResolveSavedLevel("full", true));
  prefs.SetString(theme::kThemeMotionPref, "still");
  EXPECT_EQ(MotionLevelFor(&prefs), Level::kStill);
  prefs.SetString(theme::kThemeMotionPref, "full");
  EXPECT_EQ(MotionLevelFor(&prefs), Level::kFull);
  EXPECT_EQ(MotionLevelFor(nullptr),
            ResolveSavedLevel(std::string_view(), true));
}

TEST(MagicanMotionTest, StillHasNoTravelAndNamedLevelsKeepTheirDuration) {
  EXPECT_TRUE(DurationFor(Level::kStill, kDurHandoff).is_zero());
  EXPECT_EQ(DurationFor(Level::kCalm, kDurQuick), kDurQuick);
  EXPECT_EQ(DurationFor(Level::kFull, kDurHandoff), kDurHandoff);
  EXPECT_EQ(DurationFor(Level::kCalm, kDurPress), base::Milliseconds(110));
  EXPECT_EQ(DurationFor(Level::kFull, kDurQuick + kStagger / 2),
            base::Milliseconds(220));
}

// design-language.html "Motion Ambient": a background layer's period is
// 12 s or longer and only one ambient layer shows per window. kDurDrift is
// the native ambient clock and must clear the floor; the flash budget stays
// the faster, unrelated ceiling for alarm-style loops.
TEST(MagicanMotionTest, AmbientPeriodFloorAndLayerBudgetMatchTheDesign) {
  EXPECT_EQ(kMinAmbientPeriod, base::Seconds(12));
  EXPECT_GE(kDurDrift, kMinAmbientPeriod);
  EXPECT_GE(kMinAmbientPeriod, kMinFlashPeriod);
  EXPECT_EQ(kMaxAmbientLayers, 1);
}

TEST(MagicanMotionTest, WindowMotionBudgetCapsFlourishesMomentsAndAmbient) {
  MotionBudget first;
  MotionBudget second;
  EXPECT_TRUE(first.TryAcquireFlourish(Level::kFull));
  EXPECT_TRUE(first.TryAcquireFlourish(Level::kCalm));
  EXPECT_TRUE(first.TryAcquireFlourish(Level::kFull));
  EXPECT_FALSE(first.TryAcquireFlourish(Level::kFull));
  EXPECT_FALSE(first.TryAcquireFlourish(Level::kCalm));
  EXPECT_EQ(first.flourishes(), 3);
  EXPECT_EQ(first.kept(), 2);
  // A separate window keeps its own budget.
  EXPECT_TRUE(second.TryAcquireFlourish(Level::kFull));
  EXPECT_EQ(second.kept(), 0);
  first.ReleaseFlourish();
  first.ReleaseFlourish();
  EXPECT_EQ(first.kept(), 2);
  first.ReleaseFlourish();
  EXPECT_EQ(first.kept(), 0);

  EXPECT_TRUE(first.TryAcquireMoment(Level::kFull));
  EXPECT_TRUE(first.TryAcquireMoment(Level::kCalm));
  EXPECT_FALSE(first.TryAcquireMoment(Level::kFull));
  first.ReleaseMoment();
  EXPECT_TRUE(first.TryAcquireMoment(Level::kFull));

  EXPECT_TRUE(first.AcquireAmbient(Level::kFull));
  EXPECT_FALSE(first.AcquireAmbient(Level::kCalm));
  EXPECT_TRUE(first.ambient_active());
  first.ReleaseAmbient();
  EXPECT_FALSE(first.ambient_active());
}

TEST(MagicanMotionTest, StillMotionHoldsNoBudgetSlots) {
  MotionBudget budget;
  EXPECT_FALSE(budget.TryAcquireFlourish(Level::kStill));
  EXPECT_FALSE(budget.TryAcquireMoment(Level::kStill));
  EXPECT_FALSE(budget.AcquireAmbient(Level::kStill));
  EXPECT_EQ(budget.flourishes(), 0);
  EXPECT_EQ(budget.moments(), 0);
  EXPECT_FALSE(budget.ambient_active());
}

}  // namespace
}  // namespace magican::motion
