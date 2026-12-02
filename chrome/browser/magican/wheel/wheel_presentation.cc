// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_presentation.h"

#include "base/notreached.h"
#include "cc/paint/paint_flags.h"
#include "chrome/grit/generated_resources.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect_f.h"

namespace magican::wheel {

int DriverLabelId(WheelDriver driver) {
  switch (driver) {
    case WheelDriver::kYou:
      return IDS_MAGICAN_WHEEL_YOU;
    case WheelDriver::kMagican:
      return IDS_MAGICAN_WHEEL_MAGICAN;
    case WheelDriver::kNeedsYou:
      return IDS_MAGICAN_WHEEL_NEEDS_YOU;
  }
  NOTREACHED();
}

void PaintWheelBadge(gfx::Canvas& canvas,
                     int tab_width,
                     int tab_height,
                     std::optional<WheelDriver> driver,
                     bool has_foreign_devtools,
                     SkColor foreground) {
  if ((!driver && !has_foreign_devtools) || tab_width < 8 || tab_height < 10) {
    return;
  }
  const float center_x = tab_width / 2.0f;
  const bool show_both = driver && has_foreign_devtools && tab_width >= 14;
  cc::PaintFlags flags;
  flags.setColor(foreground);
  flags.setAntiAlias(true);
  if (driver && (show_both || !has_foreign_devtools)) {
    const float driver_x = show_both ? center_x - 3.5f : center_x;
    switch (*driver) {
      case WheelDriver::kYou:
        flags.setStyle(cc::PaintFlags::kStroke_Style);
        flags.setStrokeWidth(1.0f);
        canvas.DrawCircle(gfx::PointF(driver_x, 4), 2.5f, flags);
        break;
      case WheelDriver::kMagican:
        canvas.DrawCircle(gfx::PointF(driver_x, 4), 2.5f, flags);
        break;
      case WheelDriver::kNeedsYou:
        // A short stroke and dot remain distinct even in monochrome themes.
        flags.setStrokeWidth(1.5f);
        canvas.DrawLine(gfx::PointF(driver_x, 1.5f),
                        gfx::PointF(driver_x, 4.5f), flags);
        canvas.DrawCircle(gfx::PointF(driver_x, 6), 0.85f, flags);
        break;
    }
  }
  if (has_foreign_devtools) {
    const float foreign_x = show_both ? center_x + 3.5f : center_x;
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(1.0f);
    canvas.DrawRect(gfx::RectF(foreign_x - 2, 2, 4, 4), flags);
  }
}

}  // namespace magican::wheel
