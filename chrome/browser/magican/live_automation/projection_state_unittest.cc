// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/projection_state.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::live_automation {
namespace {

// Synthetic identifiers only. A gesture epoch is part of the meaning of an
// explicit selection even when a user selects the same text twice.
struct SelectionFacts {
  uint64_t document;
  uint64_t gesture;
  uint64_t selection;
  bool operator==(const SelectionFacts&) const = default;
};

TEST(ProjectionStateTest, DuplicateHintAndNewGestureAreDifferent) {
  ProjectionState<SelectionFacts> state;
  const SelectionFacts first{7, 1, 42};
  EXPECT_EQ(state.Update(first), decltype(state)::Change::kChanged);
  const auto version = state.revision();
  EXPECT_EQ(state.Update(first), decltype(state)::Change::kSame);
  EXPECT_TRUE(state.Current(version));
  state.Update(SelectionFacts{7, 2, 42});
  EXPECT_FALSE(state.Current(version));
}

TEST(ProjectionStateTest, CoverageLossAndConsentResetRetireWork) {
  ProjectionState<SelectionFacts> state;
  const SelectionFacts first{7, 1, 42};
  state.Update(first);
  const auto version = state.revision();
  state.Invalidate();
  EXPECT_FALSE(state.Current(version));
  EXPECT_FALSE(state.facts());
  state.Update(first);
  EXPECT_FALSE(state.Current(version));
  const auto after_gap = state.revision();
  EXPECT_EQ(state.Update(std::nullopt), decltype(state)::Change::kLost);
  EXPECT_FALSE(state.Current(after_gap));
}

TEST(ProjectionStateTest, IndependentConsumersDoNotInvalidateEachOther) {
  ProjectionState<SelectionFacts> selection;
  ProjectionState<uint64_t> route;
  selection.Update(SelectionFacts{7, 1, 42});
  route.Update(7);
  const auto version = selection.revision();
  route.Invalidate();
  EXPECT_TRUE(selection.Current(version));
  selection.Update(SelectionFacts{8, 1, 42});
  EXPECT_FALSE(selection.Current(version));
}

}  // namespace
}  // namespace magican::live_automation
