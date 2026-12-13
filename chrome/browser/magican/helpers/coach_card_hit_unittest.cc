// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/coach_card_hit.h"

#include <limits>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::helpers {
namespace {

CoachPageRect Card() {
  CoachPageRect rect;
  rect.x = 10;
  rect.y = 20;
  rect.width = 100;
  rect.height = 40;
  return rect;
}

TEST(CoachCardHitTest, InteriorAndEdges) {
  const CoachPageRect card = Card();
  EXPECT_TRUE(CoachCardContainsPoint(card, 10, 20));
  EXPECT_TRUE(CoachCardContainsPoint(card, 109.9, 59.9));
  EXPECT_FALSE(CoachCardContainsPoint(card, 110, 20));
  EXPECT_FALSE(CoachCardContainsPoint(card, 10, 60));
  EXPECT_FALSE(CoachCardContainsPoint(card, 9.9, 20));
  EXPECT_FALSE(CoachCardContainsPoint(card, 10, 19.9));
}

TEST(CoachCardHitTest, RejectsEmptyAndNonFinite) {
  CoachPageRect card = Card();
  card.width = 0;
  EXPECT_FALSE(CoachPageRectUsable(card));
  EXPECT_FALSE(CoachCardContainsPoint(card, 10, 20));
  card = Card();
  card.height = -1;
  EXPECT_FALSE(CoachCardContainsPoint(card, 10, 20));
  card = Card();
  card.x = std::numeric_limits<double>::quiet_NaN();
  EXPECT_FALSE(CoachCardContainsPoint(card, 10, 20));
  EXPECT_FALSE(CoachCardContainsPoint(Card(),
                                      std::numeric_limits<double>::infinity(),
                                      20));
}

}  // namespace
}  // namespace magican::helpers
