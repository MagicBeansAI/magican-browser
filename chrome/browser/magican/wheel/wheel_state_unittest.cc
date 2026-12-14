// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_state.h"

#include <vector>

#include "base/functional/bind.h"
#include "base/test/scoped_feature_list.h"
#include "chrome/browser/magican/wheel/fake_wheel_state_provider.h"
#include "chrome/common/magican_features.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::wheel {
namespace {

class WheelStateTest : public testing::Test {
 protected:
  void TearDown() override { SetWheelStateProvider(nullptr); }
  base::test::ScopedFeatureList feature_;
  FakeWheelStateProvider provider_;
};

TEST_F(WheelStateTest, PerTabInitialStateTransitionsAndProviderTeardown) {
  feature_.InitAndEnableFeature(chrome::features::kMagicanPhase3);
  std::vector<WheelSnapshot> updates;
  WheelStateObservation observation(
      1, base::BindRepeating(
             [](std::vector<WheelSnapshot>* updates, WheelSnapshot snapshot) {
               updates->push_back(snapshot);
             },
             &updates));
  provider_.Publish(1, WheelDriver::kMagican);
  SetWheelStateProvider(&provider_);
  provider_.Publish(2, WheelDriver::kYou);
  provider_.Publish(1, WheelDriver::kNeedsYou);
  provider_.Publish(1, std::nullopt);
  provider_.Publish(1, WheelDriver::kYou);
  EXPECT_EQ(ReadWheelState(1), (WheelSnapshot{WheelDriver::kYou, 4}));
  EXPECT_EQ(ReadWheelState(2), (WheelSnapshot{WheelDriver::kYou, 1}));
  SetWheelStateProvider(nullptr);
  provider_.Publish(1, WheelDriver::kMagican);
  EXPECT_EQ(updates, (std::vector<WheelSnapshot>{{},
                                                 {WheelDriver::kMagican, 1},
                                                 {WheelDriver::kNeedsYou, 2},
                                                 {std::nullopt, 3},
                                                 {WheelDriver::kYou, 4},
                                                 {}}));
}

// v1 ships the fused UI and native automation on by default (user, 3 Dec);
// both stay kill switches (see PhaseGateHidesProvider). This checks the
// compiled-in default: browser-test launchers disable both for stock suites
// (in_process_browser_test.cc), so no browser test can.
TEST(MagicanV1DefaultsTest, FusedUiAndNativeAutomationOnByDefault) {
  EXPECT_EQ(base::FEATURE_ENABLED_BY_DEFAULT,
            chrome::features::kMagicanPhase3.default_state);
  EXPECT_EQ(base::FEATURE_ENABLED_BY_DEFAULT,
            chrome::features::kMagicanNativeAutomation.default_state);
}

TEST(MagicanV1DefaultsTest, MagicanSurfacesAreOnByDefault) {
  const std::vector<const base::Feature*> features = {
      &chrome::features::kMagicanEverydayMagic,
      &chrome::features::kMagicanEverydayMagicFrames,
      &chrome::features::kMagicanRetireDesktop,
      &chrome::features::kMagicanLeftLoom,
      &chrome::features::kMagicanComposerBar,
      &chrome::features::kMagicanVibeDevModePolicy,
      &chrome::features::kMagicanNotifiers,
      &chrome::features::kMagicanWorkspaces,
      &chrome::features::kMagicanWorkspaceMenu,
      &chrome::features::kMagicanWorkspaceSettingsRoutes,
  };
  for (const auto* feature : features) {
    EXPECT_EQ(base::FEATURE_ENABLED_BY_DEFAULT, feature->default_state)
        << feature->name;
  }
}

TEST_F(WheelStateTest, PhaseGateHidesProvider) {
  feature_.InitAndDisableFeature(chrome::features::kMagicanPhase3);
  SetWheelStateProvider(&provider_);
  bool updated = false;
  WheelStateObservation observation(
      1, base::BindRepeating(
             [](bool* updated, WheelSnapshot) { *updated = true; }, &updated));
  provider_.Publish(1, WheelDriver::kNeedsYou);
  EXPECT_EQ(ReadWheelState(1), WheelSnapshot{});
  EXPECT_FALSE(updated);
}

}  // namespace
}  // namespace magican::wheel

namespace magican::wheel {
namespace {

TEST(WheelHandoffWipeWidthTest, ClampsAndKeepsDisjointExtents) {
  EXPECT_EQ(WheelHandoffWipeWidth(100, -1.0), 0);
  EXPECT_EQ(WheelHandoffWipeWidth(100, 0.0), 0);
  EXPECT_EQ(WheelHandoffWipeWidth(100, 0.25), 25);
  EXPECT_EQ(WheelHandoffWipeWidth(100, 0.75), 75);
  EXPECT_EQ(WheelHandoffWipeWidth(100, 1.0), 100);
  EXPECT_EQ(WheelHandoffWipeWidth(100, 2.0), 100);
  EXPECT_EQ(WheelHandoffWipeWidth(-10, 0.5), 0);
}

TEST(WheelHandoffRegionsTest, IncomingAndOutgoingNeverOverlapInEitherDirection) {
  for (bool rtl : {false, true}) {
    for (double progress : {0.0, 0.25, 0.5, 1.0}) {
      const auto regions = WheelHandoffRegions(40.5f, progress, rtl);
      EXPECT_FLOAT_EQ(regions.incoming_width + regions.outgoing_width, 40.5f);
      if (rtl) {
        EXPECT_FLOAT_EQ(regions.outgoing_x, 0.0f);
        EXPECT_FLOAT_EQ(regions.incoming_x, regions.outgoing_width);
      } else {
        EXPECT_FLOAT_EQ(regions.incoming_x, 0.0f);
        EXPECT_FLOAT_EQ(regions.outgoing_x, regions.incoming_width);
      }
    }
  }
}

TEST(WheelShownHandoverHueTest, CapturesEachSideOfRawHalfway) {
  // An interruption before the raw halfway leaves the pre-handoff hue
  // showing, so the retarget starts from it.
  EXPECT_EQ(ShownHandoverHue(0.0, WheelDriver::kMagican, WheelDriver::kYou),
            WheelDriver::kYou);
  EXPECT_EQ(ShownHandoverHue(0.49, WheelDriver::kMagican, WheelDriver::kYou),
            WheelDriver::kYou);
  // At and past it, the interrupted handover's incoming driver is on
  // screen, so the retarget starts from that instead of reverting.
  EXPECT_EQ(ShownHandoverHue(0.5, WheelDriver::kMagican, WheelDriver::kYou),
            WheelDriver::kMagican);
  EXPECT_EQ(ShownHandoverHue(0.99, WheelDriver::kMagican, WheelDriver::kYou),
            WheelDriver::kMagican);
}

}  // namespace
}  // namespace magican::wheel
