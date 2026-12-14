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

DrawTextInputGate OpenCard() {
  DrawTextInputGate gate;
  gate.shown = true;
  gate.tutor_or_stage = true;
  gate.card_active = true;
  gate.card = Card();
  gate.pointer_x = 50;
  gate.pointer_y = 30;
  return gate;
}

TEST(CoachCardHitTest, DrawTextInputAdmittedOnVisibleCard) {
  EXPECT_TRUE(DrawTextInputAdmissible(OpenCard()));
}

TEST(CoachCardHitTest, DrawTextInputRefusedWithoutEveryCondition) {
  DrawTextInputGate gate = OpenCard();
  gate.shown = false;
  EXPECT_FALSE(DrawTextInputAdmissible(gate));
  gate = OpenCard();
  gate.tutor_or_stage = false;
  EXPECT_FALSE(DrawTextInputAdmissible(gate));
  gate = OpenCard();
  gate.blackboard = true;
  EXPECT_FALSE(DrawTextInputAdmissible(gate));
  gate = OpenCard();
  gate.card_active = false;
  EXPECT_FALSE(DrawTextInputAdmissible(gate));
}

TEST(CoachCardHitTest, DrawTextInputRefusedOffTheCard) {
  DrawTextInputGate gate = OpenCard();
  gate.pointer_x = 110;
  EXPECT_FALSE(DrawTextInputAdmissible(gate));
  gate = OpenCard();
  gate.pointer_y = 19.9;
  EXPECT_FALSE(DrawTextInputAdmissible(gate));
  gate = OpenCard();
  gate.pointer_x = std::numeric_limits<double>::quiet_NaN();
  EXPECT_FALSE(DrawTextInputAdmissible(gate));
  gate = OpenCard();
  gate.card.width = 0;
  EXPECT_FALSE(DrawTextInputAdmissible(gate));
}

}  // namespace
}  // namespace magican::helpers
