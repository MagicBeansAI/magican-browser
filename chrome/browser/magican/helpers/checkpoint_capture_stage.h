// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_CHECKPOINT_CAPTURE_STAGE_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_CHECKPOINT_CAPTURE_STAGE_H_

#include <string>

#include "base/files/file_path.h"
#include "chrome/browser/magican/helpers/desktop_duties.h"

namespace magican::helpers {

// Bind a production HUD lease to the configured engine and quiet session
// revision. Both are rechecked when staging the captured pixels.
ScreenCaptureStager MakeConfiguredCaptureStager();

// Browser-worker adapter for the same scoped server operations as the Desktop
// recording shortcuts. Starts without a result produce no HUD attachment.
using ScreenActionRunner =
    base::RepeatingCallback<std::optional<base::DictValue>(ScreenAction)>;
ScreenActionRunner MakeConfiguredScreenActionRunner();
NotchEngineReader MakeConfiguredNotchEngineReader();

// Arms a nonblocking UI-time fence before the worker verifies authority.
NotchDeliveryFence PinConfiguredNotchDelivery(
    const base::FilePath& runtime_root);

// Revoke the connection's window leases when the selected engine or its
// login session changes. This reads existing grants without prompting.
base::RepeatingCallback<bool()> BindHelperEngineScope();

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_CHECKPOINT_CAPTURE_STAGE_H_
