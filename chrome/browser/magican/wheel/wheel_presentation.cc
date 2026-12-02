// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_presentation.h"

#include "base/notreached.h"
#include "cc/paint/paint_flags.h"
#include "chrome/grit/generated_resources.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/point_f.h"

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
                     SkColor foreground) {
  if (!driver || tab_width < 8 || tab_height < 10) {
    return;
  }
  const float center_x = tab_width / 2.0f;
  cc::PaintFlags flags;
  flags.setColor(foreground);
  flags.setAntiAlias(true);
  switch (*driver) {
    case WheelDriver::kYou:
      flags.setStyle(cc::PaintFlags::kStroke_Style);
      flags.setStrokeWidth(1.0f);
      canvas.DrawCircle(gfx::PointF(center_x, 4), 2.5f, flags);
      break;
    case WheelDriver::kMagican:
      canvas.DrawCircle(gfx::PointF(center_x, 4), 2.5f, flags);
      break;
    case WheelDriver::kNeedsYou:
      // A short stroke and dot remain distinct even in monochrome themes.
      flags.setStrokeWidth(1.5f);
      canvas.DrawLine(gfx::PointF(center_x, 1.5f), gfx::PointF(center_x, 4.5f),
                      flags);
      canvas.DrawCircle(gfx::PointF(center_x, 6), 0.85f, flags);
      break;
  }
}

}  // namespace magican::wheel
