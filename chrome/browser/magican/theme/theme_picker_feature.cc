// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/theme/theme_picker_feature.h"

#include "base/feature_list.h"
#include "chrome/common/magican_features.h"

namespace magican::theme {

bool IsThemePickerFeatureEnabled() {
  return base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3) &&
         base::FeatureList::IsEnabled(chrome::features::kMagicanThemePicker);
}

}  // namespace magican::theme
