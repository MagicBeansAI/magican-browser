// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/common/headless_gate.h"

#include "base/logging.h"
#include "chrome/browser/headless/headless_mode_util.h"

namespace magican {

bool SkipDesktopSingletonWhenHeadless(std::string_view singleton) {
  if (!headless::IsHeadlessMode()) {
    return false;
  }
  LOG(INFO) << "magican " << singleton << ": headless browser; not started";
  return true;
}

}  // namespace magican
