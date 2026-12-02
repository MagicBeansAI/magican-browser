// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_LANE_PARTITION_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_LANE_PARTITION_H_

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

// Adds the throttle for a WebContents BlockLaneEscapedPopup marked. Called
// from Chrome's throttle registration for every navigation.
void MaybeAddLanePopupNavigationThrottle(
    content::NavigationThrottleRegistry& registry);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_LANE_PARTITION_H_
