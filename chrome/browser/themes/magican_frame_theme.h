// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_THEMES_MAGICAN_FRAME_THEME_H_
#define CHROME_BROWSER_THEMES_MAGICAN_FRAME_THEME_H_

#include "base/memory/scoped_refptr.h"
#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "chrome/browser/themes/custom_theme_supplier.h"

namespace magican::theme {

// A new supplier instance for `palette`. The caller keeps one instance per
// id. ColorProviderKey equality uses the pointer, so the colors are not
// mutated in place when the id changes.
scoped_refptr<CustomThemeSupplier> CreateFrameSupplier(
    const FramePalette& palette);

// Provider keys cache suppliers by address. This preview supplier stays
// stable for the lifetime of the process.
CustomThemeSupplier* PreviewFrameSupplier(const FramePalette& palette);

}  // namespace magican::theme

#endif  // CHROME_BROWSER_THEMES_MAGICAN_FRAME_THEME_H_
