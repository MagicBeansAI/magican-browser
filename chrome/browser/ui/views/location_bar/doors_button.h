// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_LOCATION_BAR_DOORS_BUTTON_H_
#define CHROME_BROWSER_UI_VIEWS_LOCATION_BAR_DOORS_BUTTON_H_

namespace magican {

// Not a command id. The location bar looks the button up by this view id.
inline constexpr int kDoorsButtonViewId = 90413014;

// The facts LocationBarView already has. The verb feature is not one of them:
// Go · Do · Teach stay behind CanUseMagicanVerbs, and this button does not.
struct DoorsButtonContext {
  bool has_browser = false;
  bool normal_window = false;
  bool regular_profile = false;
  bool popup = false;
  bool full_webui_omnibox = false;
};

inline bool ShouldShowDoorsButton(const DoorsButtonContext& context) {
  return context.has_browser && context.normal_window &&
         context.regular_profile && !context.popup &&
         !context.full_webui_omnibox;
}

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_LOCATION_BAR_DOORS_BUTTON_H_
