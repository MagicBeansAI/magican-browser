// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_PURPOSES_CLUSTER_LOOSE_TABS_H_
#define CHROME_BROWSER_MAGICAN_PURPOSES_CLUSTER_LOOSE_TABS_H_

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/callback_forward.h"

class TabStripModel;

namespace magican::purposes {

// Call from the native tab-strip menu on the UI thread.
bool CanClusterLooseTabs(const TabStripModel& strip);
// Empty when filing can run. Otherwise the sentence the overview shows
// instead of a live File button. CanClusterLooseTabs is this being empty.
// The same editability check gates the offer and the start of the job.
std::string LooseFilingDeclineReason(const TabStripModel& strip);
// `on_settled` runs on the UI thread after the job ends, including a
// failure or a no-op, and after the in-flight flag is cleared.
void ClusterLooseTabs(TabStripModel& strip, base::OnceClosure on_settled);
// The tab menu has no overview to republish.
void ClusterLooseTabs(TabStripModel& strip);

using LooseTabClusters = std::vector<std::vector<size_t>>;
std::optional<LooseTabClusters> ParseLooseTabClusters(std::string_view response,
                                                      size_t tab_count);

// Tests pause the worker so an open overview can read the in-flight
// snapshot, then deliver success or failure on the thread that asked.
void HoldLooseFilingForTest(bool hold);
void CompleteLooseFilingForTest(TabStripModel& strip,
                                std::optional<LooseTabClusters> clusters);

}  // namespace magican::purposes

#endif  // CHROME_BROWSER_MAGICAN_PURPOSES_CLUSTER_LOOSE_TABS_H_
