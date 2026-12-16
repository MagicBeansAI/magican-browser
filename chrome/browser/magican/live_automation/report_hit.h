// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_REPORT_HIT_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_REPORT_HIT_H_

#include <cstdint>

#include "base/functional/callback.h"
#include "ui/accessibility/ax_tree_id.h"

namespace magican::live_automation {

// Read-only renderer probe. The caller must separately recheck the document,
// projection revision and authority when the reply arrives.
void ProbeReportTarget(ui::AXTreeID tree,
                       int32_t node,
                       base::OnceCallback<void(bool)> done);

}  // namespace magican::live_automation
#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_REPORT_HIT_H_
