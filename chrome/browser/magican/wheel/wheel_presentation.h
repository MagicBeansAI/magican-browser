// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_PRESENTATION_H_
#define CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_PRESENTATION_H_

#include <optional>

#include "chrome/browser/magican/wheel/wheel_state.h"
#include "third_party/skia/include/core/SkColor.h"

namespace gfx {
class Canvas;
}

namespace magican::wheel {

int DriverLabelId(WheelDriver driver);

// The compact mark occupies the tab's top edge, above its alert/close row.
void PaintWheelBadge(gfx::Canvas& canvas,
                     int tab_width,
                     int tab_height,
                     std::optional<WheelDriver> driver,
                     bool has_foreign_devtools,
                     SkColor foreground);

}  // namespace magican::wheel

#endif  // CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_PRESENTATION_H_
