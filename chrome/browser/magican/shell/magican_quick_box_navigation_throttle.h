// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_QUICK_BOX_NAVIGATION_THROTTLE_H_
#define CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_QUICK_BOX_NAVIGATION_THROTTLE_H_

namespace content {
class NavigationThrottleRegistry;
}  // namespace content

namespace magican::shell {

// Magican: keeps the quick box's main frame on /hud. Any other document
// navigation (including redirects and loads without a URL loader) is
// cancelled before it commits, and an http(s) one continues in a browser tab.
// Added only for the quick box's WebContents.
void MaybeAddQuickBoxNavigationThrottle(
    content::NavigationThrottleRegistry& registry);

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_QUICK_BOX_NAVIGATION_THROTTLE_H_
