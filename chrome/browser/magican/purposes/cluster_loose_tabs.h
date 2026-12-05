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

class TabStripModel;

namespace magican::purposes {

// Call from the native tab-strip menu on the UI thread.
bool CanClusterLooseTabs(const TabStripModel& strip);
// Empty when filing can run. Otherwise the sentence the overview shows
// instead of a live File button. CanClusterLooseTabs is this being empty.
std::string LooseFilingDeclineReason(const TabStripModel& strip);
void ClusterLooseTabs(TabStripModel& strip);

using LooseTabClusters = std::vector<std::vector<size_t>>;
std::optional<LooseTabClusters> ParseLooseTabClusters(std::string_view response,
                                                      size_t tab_count);

}  // namespace magican::purposes

#endif  // CHROME_BROWSER_MAGICAN_PURPOSES_CLUSTER_LOOSE_TABS_H_
