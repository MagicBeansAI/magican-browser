// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_PURPOSES_TAB_PURPOSES_H_
#define CHROME_BROWSER_MAGICAN_PURPOSES_TAB_PURPOSES_H_

#include <cstdint>
#include <optional>
#include <string>

#include "base/functional/callback_helpers.h"
#include "chrome/browser/magican/wheel/wheel_state.h"
#include "components/saved_tab_groups/public/saved_tab_group.h"

class Profile;
class TabStripModel;

namespace content {
class WebContents;
}

namespace tabs {
class TabInterface;
}

namespace magican::purposes {

// UI-thread entry points. No purpose is exposed for an ineligible document.
std::optional<tab_groups::TabGroupPurpose> PurposeForTab(
    tabs::TabInterface& tab);
std::optional<tab_groups::TabGroupPurpose> SavedPurposeForGroup(
    TabStripModel& strip,
    const tab_groups::TabGroupId& group);

// The chip a Magican tab row shows for its purpose (tabs-two-kinds.html,
// "Which tab is whose"): Teach for a Lesson, Thread for a Thread. Do, Loose,
// ungrouped and borrowed tabs have none. The tab's group must already carry
// the saved purpose.
std::optional<wheel::TabPurposeLabel> PurposeLabelForTab(
    tabs::TabInterface& tab);

// The native caller has correlated a successful acknowledgment with the
// pending action, source tab, and validated engine/workspace. Use its
// canonical session ID for Thread, execution ID for Do (kTask), or lesson ID
// for Teach, and supply the validated engine/workspace as storage_scope.
// Recheck the document before assigning. Task assignment creates a new group
// for an ungrouped, eligible source and leaves existing groups alone.
bool AssignPurposeToTab(tabs::TabInterface& tab,
                        int64_t navigation_id,
                        const tab_groups::TabGroupPurpose& purpose);

void TagTaskGroup(TabStripModel& strip,
                  const tab_groups::TabGroupId& group,
                  const std::string& execution_id);

// A Thread or Tutor caller retains the returned lease for its live work. This
// veto is independent of visual group membership and safe after tab closure.
[[nodiscard]] base::ScopedClosureRunner ProtectTabWhilePurposeActive(
    content::WebContents& contents);
bool HasLivePurposeWork(content::WebContents& contents);

bool CanWritePurposes(Profile& profile);
bool IsLooseTabEligible(tabs::TabInterface& tab);

}  // namespace magican::purposes

#endif  // CHROME_BROWSER_MAGICAN_PURPOSES_TAB_PURPOSES_H_
