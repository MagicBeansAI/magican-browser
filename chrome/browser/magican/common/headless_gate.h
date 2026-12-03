// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_COMMON_HEADLESS_GATE_H_
#define CHROME_BROWSER_MAGICAN_COMMON_HEADLESS_GATE_H_

#include <string_view>

namespace magican {

// T5 (plans/work/out/design-C2-t5-no-cft.md §3, "Mac hygiene"): a --headless
// browser, such as the fenced instance Magician supervises beside the user's
// own browser, never starts a desktop singleton: anything that binds a
// per-user socket, takes a per-user lock, registers with the OS or shows UI
// (the settings and credential bridges, the host gateway, the host relay,
// the Edge worker, the helpers supervisor, the menu-bar shell). Each one's
// start function calls this first and returns when it is true. Logs one line
// naming `singleton` when it skips. The automation service is not gated:
// serving lanes is the headless browser's purpose.
bool SkipDesktopSingletonWhenHeadless(std::string_view singleton);

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_COMMON_HEADLESS_GATE_H_
