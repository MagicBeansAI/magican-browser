// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/app_open_bridge.h"

namespace magican::shell {

bool OpenAppPath(std::string_view path) {
  // P2-06's attention window is C2's controller. This branch has no
  // shell, and the route stays forwarded, so this body is not live.
  // C2 replaces this file. See inbox/C2.md.
  (void)path;
  return false;
}

}  // namespace magican::shell
