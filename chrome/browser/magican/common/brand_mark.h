// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_COMMON_BRAND_MARK_H_
#define CHROME_BROWSER_MAGICAN_COMMON_BRAND_MARK_H_

#include "ui/base/models/image_model.h"

namespace magican {

// The still 16 DIP tile for trusted browser controls, with its clear space.
ui::ImageModel MakeFrameBrandMark();

// The approved 16 DIP raster mark for small native surfaces. This is always
// static; live Star placements use the vector rig separately.
ui::ImageModel MakeStaticFrameBrandMark16();

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_COMMON_BRAND_MARK_H_
