// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/theme/magican_theme_document.h"

#include "chrome/common/magican_theme.mojom.h"
#include "content/public/browser/visibility.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::theme {
namespace {

using AmbientState = chrome::mojom::MagicanAmbientState;
using content::Visibility;

TEST(MagicanAmbientStateTest, OnlyTheVisibleSlotOwnerRuns) {
  EXPECT_EQ(AmbientStateFor(true, Visibility::VISIBLE, false),
            AmbientState::kRunning);
}

// A hidden or minimised window reports HIDDEN; a window covered by others
// reports OCCLUDED. Both keep the owner's frame and pause it.
TEST(MagicanAmbientStateTest, HiddenOrOccludedWindowPausesTheOwner) {
  EXPECT_EQ(AmbientStateFor(true, Visibility::HIDDEN, false),
            AmbientState::kPaused);
  EXPECT_EQ(AmbientStateFor(true, Visibility::OCCLUDED, false),
            AmbientState::kPaused);
}

TEST(MagicanAmbientStateTest, BatterySaverPausesEvenWhenVisible) {
  EXPECT_EQ(AmbientStateFor(true, Visibility::VISIBLE, true),
            AmbientState::kPaused);
  EXPECT_EQ(AmbientStateFor(true, Visibility::OCCLUDED, true),
            AmbientState::kPaused);
}

// A background, detached or non-tab document never takes the window's one
// layer, whatever its visibility or the Battery Saver state.
TEST(MagicanAmbientStateTest, NonOwnerIsInactiveInEveryState) {
  for (const auto visibility :
       {Visibility::HIDDEN, Visibility::OCCLUDED, Visibility::VISIBLE}) {
    for (const bool battery_saver : {false, true}) {
      EXPECT_EQ(AmbientStateFor(false, visibility, battery_saver),
                AmbientState::kInactive);
    }
  }
}

}  // namespace
}  // namespace magican::theme
