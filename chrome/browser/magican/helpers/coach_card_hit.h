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

// What the Draw surface checks before it takes keyboard focus for a text
// field on its card. The pointer is in the same space as `card`.
struct DrawTextInputGate {
  // Presented, committed, wanted and on screen.
  bool shown = false;
  // The lease belongs to the Tutor or Stage.
  bool tutor_or_stage = false;
  // The blackboard owns keyboard focus while it is open.
  bool blackboard = false;
  // The page has published a card rectangle.
  bool card_active = false;
  CoachPageRect card;
  double pointer_x = 0;
  double pointer_y = 0;
};

// True only when the field was clicked on the visible card, which is the
// only place the click-through panel lets a click reach the page.
inline bool DrawTextInputAdmissible(const DrawTextInputGate& gate) {
  return gate.shown && gate.tutor_or_stage && !gate.blackboard &&
         gate.card_active &&
         CoachCardContainsPoint(gate.card, gate.pointer_x, gate.pointer_y);
}

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_COACH_CARD_HIT_H_
