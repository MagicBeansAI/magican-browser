// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_RETIRED_HOST_COLUMN_H_
#define CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_RETIRED_HOST_COLUMN_H_

#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"

// A visible tool keeps `live_bounds`. A retired host replaces them, so a tool
// that was just showing cannot keep painting that rect. The next tool passes
// its own live rect and is placed again.
inline gfx::Rect RetiredHostPanelBounds(bool drops_column,
                                        const gfx::Rect& live_bounds) {
  return drops_column ? gfx::Rect() : live_bounds;
}

// A retired host adds nothing to the window minimum. A live tool keeps
// `panel_minimum`, and the caller adds the inset only when that width is
// positive.
inline gfx::Size RetiredHostPanelMinimum(bool drops_column,
                                         const gfx::Size& panel_minimum) {
  return drops_column ? gfx::Size() : panel_minimum;
}

#endif  // CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_RETIRED_HOST_COLUMN_H_
