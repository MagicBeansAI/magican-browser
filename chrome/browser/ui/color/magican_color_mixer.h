// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_COLOR_MAGICAN_COLOR_MIXER_H_
#define CHROME_BROWSER_UI_COLOR_MAGICAN_COLOR_MIXER_H_

namespace ui {
class ColorProvider;
struct ColorProviderKey;
}  // namespace ui

// Adds the Magican driver colours (kColorMagicanDriver*) to `provider`. The
// chip colours follow `key`'s color mode, which is the Magican frame theme's
// mode when that theme paints the window.
void AddMagicanColorMixer(ui::ColorProvider* provider,
                          const ui::ColorProviderKey& key);

#endif  // CHROME_BROWSER_UI_COLOR_MAGICAN_COLOR_MIXER_H_
