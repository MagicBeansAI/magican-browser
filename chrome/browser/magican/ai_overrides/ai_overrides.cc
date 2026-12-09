// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/ai_overrides/ai_overrides.h"

#include <functional>
#include <iterator>

#include "chrome/browser/context_hub/features.h"
#include "chrome/browser/glic/public/features.h"
#include "chrome/common/chrome_features.h"
#include "components/compose/core/browser/compose_features.h"
#include "components/contextual_tasks/public/features.h"
#include "components/lens/lens_features.h"
#include "media/base/media_switches.h"

namespace magican {

std::vector<base::FeatureList::FeatureOverrideInfo>
ChromiumAiFeatureOverrides() {
  // On by default at this pin, plus features a trial could turn on. Print,
  // menu simplification, and web image search stay available.
  const base::Feature* const kDisabled[] = {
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
  std::vector<base::FeatureList::FeatureOverrideInfo> overrides;
  overrides.reserve(std::size(kDisabled));
  for (const base::Feature* feature : kDisabled) {
    overrides.emplace_back(std::cref(*feature),
                           base::FeatureList::OVERRIDE_DISABLE_FEATURE);
  }
  return overrides;
}

}  // namespace magican
