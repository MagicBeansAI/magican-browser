// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/ai_overrides/ai_overrides.h"

#include <iterator>

#include "chrome/browser/context_hub/features.h"
#include "chrome/browser/glic/public/features.h"
#include "chrome/common/chrome_features.h"
#include "components/compose/core/browser/compose_features.h"
#include "components/contextual_tasks/public/features.h"
#include "components/lens/lens_features.h"
#include "media/base/media_switches.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican {
namespace {

TEST(ChromiumAiFeatureOverridesTest, DisablesEachContextMenuFeature) {
  const base::Feature* const kExpected[] = {
      &compose::features::kEnableCompose,
      &lens::features::kLensOverlay,
      &lens::features::kLensStandalone,
      &media::kContextMenuSearchForVideoFrame,
      &features::kGlic,
      &features::kGlicShareImage,
      &features::kGlicArchiveConversation,
      &features::kGlicSuggestionContextMenu,
      &features::kGlicContextMenu,
      &features::kGlicTextSelectionContextMenu,
      &contextual_tasks::kContextualTasks,
      &contextual_tasks::kContextualTasksContextMenu,
      &features::kIndigo,
      &features::kIndigoContextMenu,
      &context_hub::features::kMemoryBanks,
  };
  const std::vector<base::FeatureList::FeatureOverrideInfo> overrides =
      ChromiumAiFeatureOverrides();
  ASSERT_EQ(overrides.size(), std::size(kExpected));
  for (const base::Feature* feature : kExpected) {
    int matches = 0;
    for (const auto& override : overrides) {
      if (&override.first.get() == feature) {
        EXPECT_EQ(override.second, base::FeatureList::OVERRIDE_DISABLE_FEATURE);
        ++matches;
      }
    }
    EXPECT_EQ(matches, 1) << feature->name;
  }
}

}  // namespace
}  // namespace magican
