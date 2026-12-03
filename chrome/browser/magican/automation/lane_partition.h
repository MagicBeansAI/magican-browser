// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_LANE_PARTITION_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_LANE_PARTITION_H_

#include "base/functional/callback.h"

namespace content {
class NavigationThrottleRegistry;
class StoragePartition;
class WebContents;
}  // namespace content

// Contract v1.3 (P5-headless (a)): which jar a lane-derived WebContents is
// in, and the guard for a window a lane page opens in another jar.
namespace magican::automation {

// The primary main frame's storage partition. Null without one.
content::StoragePartition* PartitionOf(content::WebContents* contents);

// `contents` lives in one of the tab-less lane slots (partition domain
// tabless::kPartitionDomain): an offscreen target, a promoted lane tab, or
// a window one of them opened.
bool InLanePartition(content::WebContents* contents);

// X1 C-2: a page in a lane slot opened `popup` in another partition (a
// renderer-opened window with a suppressed opener gets a fresh default
// SiteInstance). The popup would load the lane page's URL with the user's
// own cookies. It is marked: every navigation in it is cancelled before a
// request leaves, and its tab is closed once it has one.
void BlockLaneEscapedPopup(content::WebContents* popup);

// Adds the throttle for a navigation that would act in another jar on a
// lane page's behalf. Called from Chrome's throttle registration for every
// navigation, before any request leaves:
// - a WebContents BlockLaneEscapedPopup marked;
// - a renderer-initiated navigation whose initiator frame is in a lane slot
//   while the navigated contents is not (review I3: an agent's Cmd/Ctrl- or
//   middle-click goes through OpenURLFromTab and Navigate(), which load a
//   new default-partition tab before any observer hears of it), unless
//   SD7 says the initiator tab's latest activating input was the user's.
void MaybeAddLanePopupNavigationThrottle(
    content::NavigationThrottleRegistry& registry);

// SD7 for the rule above: whether the latest activating input on the tab
// showing `initiator` was the user's own (not CDP, not native Magican input)
// and recent. Installed by BrowserAutomationHost; without it every such
// navigation is cancelled.
using LaneUserInputQuery =
    base::RepeatingCallback<bool(content::WebContents* initiator)>;
void SetLaneUserInputQuery(LaneUserInputQuery query);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_LANE_PARTITION_H_
