// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_PURPOSES_PURPOSE_STRIP_H_
#define CHROME_BROWSER_MAGICAN_PURPOSES_PURPOSE_STRIP_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "components/saved_tab_groups/public/saved_tab_group.h"
#include "url/gurl.h"

namespace magican::purposes {

// One tab the strip and the overview can both name. `session_id` is the
// session-restore id. Collapse and discard keep it. Ids that are not positive
// are ignored.
struct PurposeTab {
  int32_t session_id = 0;
  tab_groups::TabGroupPurposeKind purpose = tab_groups::TabGroupPurposeKind::kLoose;
  // Stable across tabs of one purpose. Loose tabs share "loose". Two groups
  // of the same kind keep different ids, so the overview does not merge them.
  std::string purpose_id;
  std::string purpose_label;
  std::string title;
  bool pinned = false;
  bool discarded = false;
  bool active = false;
};

// Whether "File the matches" can run. `reason` is shown when it cannot.
// Leave stays a separate action. Dispatch still checks CanClusterLooseTabs.
struct LooseFilingOffer {
  bool available = false;
  std::string reason;
};

enum class PurposeChipKind {
  kThread,
  kTask,
  kLesson,
  kLoose,
  kResting,
};

struct PurposeChip {
  PurposeChipKind kind = PurposeChipKind::kLoose;
  int count = 0;
};

struct PurposeStripLayout {
  tab_groups::TabGroupPurposeKind expanded =
      tab_groups::TabGroupPurposeKind::kLoose;
  // Session ids that stay in the strip: pinned tabs, and tabs of the expanded
  // purpose, that are not discarded.
  std::vector<int32_t> visible_session_ids;
  // Background purposes, then Resting. The expanded purpose is not a chip.
  std::vector<PurposeChip> chips;
};

// The active tab's purpose stays expanded. With no active id, Loose does.
PurposeStripLayout LayoutPurposeStrip(base::span<const PurposeTab> tabs);

// Resting is discard. A pinned tab, an unknown id, and a tab that is already
// discarded are refused. A successful rest keeps `session_id`.
bool CanRestTab(const PurposeTab& tab);
bool MarkRested(PurposeTab& tab);

// Grouped purposes use Chromium's group collapse. The expanded purpose stays
// open. Ungrouped Loose tabs have no group to collapse; the strip does not
// hide their views.
bool BackgroundGroupCollapsed(tab_groups::TabGroupPurposeKind expanded,
                              tab_groups::TabGroupPurposeKind group);

enum class OverviewRequestKind {
  // The document opened, or the fragment is only a snapshot. Not a confirm.
  kOpen,
  kConfirmLoose,
  kLeaveLoose,
  kRest,
  kFocus,
  kClose,
  kIgnore,
};

struct OverviewRequest {
  OverviewRequestKind kind = OverviewRequestKind::kIgnore;
  int32_t session_id = 0;
};

// `chrome-untrusted://magican-app/tab-overview#snapshot=` plus the tab list.
// `expanded` in that JSON is the active tab's purpose id, not the kind.
// Opening this URL is `kOpen` and does not confirm Loose.
GURL OverviewDocumentUrl(base::span<const PurposeTab> tabs,
                         const LooseFilingOffer& filing);

OverviewRequest ParseOverviewFragment(std::string_view fragment);

// The JSON object carried in a snapshot fragment. Empty when the fragment is
// an action or is not a snapshot.
std::optional<std::string> OverviewSnapshotJson(std::string_view fragment);

}  // namespace magican::purposes

#endif  // CHROME_BROWSER_MAGICAN_PURPOSES_PURPOSE_STRIP_H_
