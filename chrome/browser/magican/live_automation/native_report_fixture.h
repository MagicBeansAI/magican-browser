// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_NATIVE_REPORT_FIXTURE_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_NATIVE_REPORT_FIXTURE_H_

#include "base/functional/callback.h"
#include "chrome/browser/magican/automation/tab_key.h"

class GURL;
namespace content {
class WebContents;
}
namespace magican::automation {
class AutomationHost;
}
namespace magican::live_automation {
class PairedStream;
void RunNativeReport(PairedStream& stream,
                     automation::AutomationHost& hello_only,
                     content::WebContents& tab,
                     automation::TabKey key,
                     const GURL& page,
                     base::RepeatingCallback<bool()> active);
}  // namespace magican::live_automation

#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_NATIVE_REPORT_FIXTURE_H_
