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
bool SamePairedLocalSet(const base::DictValue& left,
                        const base::DictValue& right);
bool SameConfirmedPairedOffer(const base::DictValue& saved,
                              const base::DictValue& current);
bool CanResumePairedPlan(const base::DictValue& plan,
                         const base::ListValue& selection,
                         const base::DictValue& current_primary,
                         bool verified_code_present);

// A selected secondary may require a relaunch even when primary is active.
bool PairedJoinNeedsRestart(bool secondary_restart, bool primary_restart);
bool ValidatePairedRecoveryRows(const base::DictValue& plan,
                                const base::ListValue& selection);
bool IsSelectedPairedOffer(const base::DictValue& plan,
                           const base::DictValue& offer);

// Pure. Marks each row paired iff its workspaceId is in paired_workspace_ids.
base::ListValue MarkJoinWorkspacesPaired(
    base::ListValue rows,
    const std::vector<std::string>& paired_workspace_ids);

// Pure. Keep every confirmed Workspace offer. Refuse mismatched principals
// or conflicting profile IDs for a shared set before any membership write.
std::optional<std::vector<base::DictValue>> ValidatePairedOffersBySignInSet(
    std::vector<base::DictValue> offers);

}  // namespace magican::welcome

#endif  // CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_SYNC_JOIN_PLAN_H_
