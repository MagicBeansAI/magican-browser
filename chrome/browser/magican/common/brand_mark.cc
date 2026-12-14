// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/common/brand_mark.h"

#include "chrome/grit/theme_resources.h"
#include "ui/base/resource/resource_bundle.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/image/canvas_image_source.h"
#include "ui/gfx/image/image_skia.h"

namespace magican {

ui::ImageModel MakeStaticFrameBrandMark16() {
  const gfx::ImageSkia& mark =
      *ui::ResourceBundle::GetSharedInstance().GetImageSkiaNamed(
          IDR_MAGICAN_FRAME_MARK_16);
  return ui::ImageModel::FromImageSkia(mark);
}

ui::ImageModel MakeFrameBrandMark() {
  const gfx::ImageSkia& mark =
      *ui::ResourceBundle::GetSharedInstance().GetImageSkiaNamed(
          IDR_MAGICAN_FRAME_MARK_16);
  // One orb is one eighth of the 16 DIP tile on each side.
  constexpr int kClearSpace = 2;
  return ui::ImageModel::FromImageSkia(
      gfx::CanvasImageSource::CreatePadded(mark, gfx::Insets(kClearSpace)));
}

}  // namespace magican
