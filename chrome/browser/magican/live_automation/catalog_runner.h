// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_CATALOG_RUNNER_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_CATALOG_RUNNER_H_

#include <string>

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
bool RunCatalog(PairedStream& stream,
                automation::AutomationHost& hello_only,
                content::WebContents& tab,
                automation::TabKey key,
                const GURL& page,
                const std::string& scenario,
                base::RepeatingCallback<bool()> active);
}  // namespace magican::live_automation

#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_CATALOG_RUNNER_H_
