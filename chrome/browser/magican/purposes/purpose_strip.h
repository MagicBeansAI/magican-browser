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
#include "chrome/browser/magican/wheel/wheel_state.h"
#include "components/saved_tab_groups/public/saved_tab_group.h"
#include "url/gurl.h"

class BrowserWindowInterface;

namespace content {
class RenderFrameHost;
class WebContents;
}  // namespace content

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
  // Display only. Neither field authorizes work on this tab.
  std::optional<wheel::WheelDriver> driver;
  bool live_media_capture = false;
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

// One named purpose in the tabs rail, in strip order. Discarded tabs are
// counted only in the Resting group, which is last. `id` is the saved purpose
// id, or "resting". A row is that id together with `kind`: the same stored id
// can name two kinds. `label` is that record's label, or "Resting".
struct PurposeGroup {
  std::string id;
  std::string label;
  PurposeChipKind kind = PurposeChipKind::kLoose;
  int count = 0;
  bool current = false;
  std::vector<int32_t> session_ids;
};

struct PurposeStripLayout {
  tab_groups::TabGroupPurposeKind expanded =
      tab_groups::TabGroupPurposeKind::kLoose;
  // The active tab's purpose id. "loose" when no active tab has an id.
  std::string expanded_purpose_id;
  // Both the kind and the saved id. The same stored id can name two kinds.
  bool IsExpanded(tab_groups::TabGroupPurposeKind kind,
                  std::string_view purpose_id) const;
  // "resting" when the active tab is discarded. Otherwise the purpose id.
  // The discarded flag decides. A saved id may use the same word.
  std::string current_group_id;
  // Pinned tabs, plus the current working set. That set is the expanded
  // purpose's live tabs, or the discarded tabs when Resting is current.
  std::vector<int32_t> visible_session_ids;
  // Live tabs outside that working set, rolled up by kind, then Resting.
  std::vector<PurposeChip> chips;
  // Every named group, including the current one, Loose, and Resting.
  std::vector<PurposeGroup> groups;
};

// The active tab's purpose stays expanded. With no active id, Loose does.
PurposeStripLayout LayoutPurposeStrip(base::span<const PurposeTab> tabs);

// Resting is discard. A pinned tab, an unknown id, and a tab that is already
// discarded are refused. A successful rest keeps `session_id`.
bool CanRestTab(const PurposeTab& tab);
bool MarkRested(PurposeTab& tab);

// Kind-level check. Two groups of one kind are not one purpose. The rail folds
// with BackgroundPurposeCollapsed. Ungrouped Loose tabs have no group to
// collapse; the strip does not hide their views.
bool BackgroundGroupCollapsed(tab_groups::TabGroupPurposeKind expanded,
                              tab_groups::TabGroupPurposeKind group);
bool BackgroundPurposeCollapsed(std::string_view expanded_purpose_id,
                                std::string_view group_purpose_id);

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

// The native sheet owns its WebContents independently of the tab strip.
void RegisterOverviewHost(content::WebContents& contents,
                          BrowserWindowInterface& window);
bool IsOwnedOverviewDocument(content::RenderFrameHost& frame);

OverviewRequest ParseOverviewFragment(std::string_view fragment);

// The JSON object carried in a snapshot fragment. Empty when the fragment is
// an action or is not a snapshot.
std::optional<std::string> OverviewSnapshotJson(std::string_view fragment);

}  // namespace magican::purposes

#endif  // CHROME_BROWSER_MAGICAN_PURPOSES_PURPOSE_STRIP_H_
