// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_THEME_THEME_PICKER_FEATURE_H_
#define CHROME_BROWSER_MAGICAN_THEME_THEME_PICKER_FEATURE_H_

namespace magican::theme {

// Whether the toolbar theme picker is on. Lives behind a function so callers
// inside namespace chrome do not have to include magican_features.h, whose
// chrome::features namespace would shadow ::features for them.
bool IsThemePickerFeatureEnabled();

}  // namespace magican::theme

#endif  // CHROME_BROWSER_MAGICAN_THEME_THEME_PICKER_FEATURE_H_
