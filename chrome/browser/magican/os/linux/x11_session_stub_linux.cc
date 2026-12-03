// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// A build without ozone_platform_x11 has no X client: no display opens.

#include "chrome/browser/magican/os/linux/x11_session_linux.h"

namespace magican::os {

bool X11DisplayOpens() {
  return false;
}

std::optional<bool> X11HasXInput2() {
  return std::nullopt;
}

std::optional<bool> X11ProbeRawKeyEvents() {
  return std::nullopt;
}

std::optional<base::ProcessId> X11ActiveWindowPid() {
  return std::nullopt;
}

}  // namespace magican::os
