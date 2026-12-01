// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_CHECKPOINT_CAPTURE_STAGE_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_CHECKPOINT_CAPTURE_STAGE_H_

#include <string>

#include "chrome/browser/magican/helpers/desktop_duties.h"

namespace magican::helpers {

// Both values are selected at browser launch. The account is the existing
// origin-scoped keychain lookup identifier, and is not a credential.
ScreenCaptureStager MakeCheckpointCaptureStager(std::string origin,
                                                std::string account);

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_CHECKPOINT_CAPTURE_STAGE_H_
