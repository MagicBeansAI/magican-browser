// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_COACH_CARD_HIT_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_COACH_CARD_HIT_H_

#include <cmath>

namespace magican::helpers {

// A coach card rectangle in the same space as the draw view: origin at the
// top left, y growing downward, units in CSS pixels / view points.
struct CoachPageRect {
  double x = 0;
  double y = 0;
  double width = 0;
  double height = 0;
};

inline bool CoachPageRectUsable(const CoachPageRect& rect) {
  return std::isfinite(rect.x) && std::isfinite(rect.y) &&
         std::isfinite(rect.width) && std::isfinite(rect.height) &&
         rect.width > 0 && rect.height > 0;
}

// True when `x`, `y` lies inside `page`. The right and bottom edges are
// outside, so two adjacent cards do not both claim the shared edge.
inline bool CoachCardContainsPoint(const CoachPageRect& page,
                                   double x,
                                   double y) {
  if (!CoachPageRectUsable(page) || !std::isfinite(x) || !std::isfinite(y)) {
    return false;
  }
  return x >= page.x && x < page.x + page.width && y >= page.y &&
         y < page.y + page.height;
}

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_COACH_CARD_HIT_H_
