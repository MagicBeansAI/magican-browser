// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/app_open_bridge.h"

#include "base/compiler_specific.h"

namespace magican::shell {

// This branch has no shell target. The definition is weak so C2's
// strong OpenAppPath is the one that links. Theirs must stay strong.
WEAK_SYMBOL bool OpenAppPath(std::string_view path) {
  (void)path;
  return false;
}

}  // namespace magican::shell
