// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_SYNC_JOIN_PLAN_H_
#define CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_SYNC_JOIN_PLAN_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/values.h"

namespace magican::welcome {

// Hub-issued, non-secret exact pairing and Browser Sync grant stamp.
bool IsValidPairedPipeStamp(std::string_view stamp);
bool SamePairedPipeStamp(std::string_view saved, std::string_view current);

// Matches only the durable authority tuple; confirmation is checked live.
bool SameConfirmedPairedOffer(const base::DictValue& saved,
                              const base::DictValue& current);
bool CanResumePairedPlan(const base::DictValue& plan,
                         const base::ListValue& selection,
                         const base::DictValue& current_primary,
                         bool verified_code_present);

// Pure. Marks each row paired iff its workspaceId is in paired_workspace_ids.
base::ListValue MarkJoinWorkspacesPaired(
    base::ListValue rows,
    const std::vector<std::string>& paired_workspace_ids);

// Pure. Keeps one confirmed offer per sign-in set; refuses empty offers,
// mismatched principals, or conflicting bindings/profile IDs for one set.
std::optional<std::vector<base::DictValue>> DeduplicatePairedOffersBySignInSet(
    std::vector<base::DictValue> offers);

}  // namespace magican::welcome

#endif  // CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_SYNC_JOIN_PLAN_H_
