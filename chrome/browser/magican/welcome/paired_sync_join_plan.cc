// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/paired_sync_join_plan.h"

#include <algorithm>
#include <map>
#include <ranges>
#include <utility>

#include "base/strings/string_util.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"

namespace magican::welcome {

bool IsValidPairedPipeStamp(std::string_view stamp) {
  return stamp.size() == 64 &&
         base::ContainsOnlyChars(stamp, "0123456789abcdef");
}

bool SamePairedPipeStamp(std::string_view saved, std::string_view current) {
  return IsValidPairedPipeStamp(saved) && saved == current;
}

bool SameConfirmedPairedOffer(const base::DictValue& saved,
                              const base::DictValue& current) {
  const auto* saved_principal = saved.FindString("principal");
  const auto* current_principal = current.FindString("principal");
  const auto* saved_workspace = saved.FindString("workspace_id");
  const auto* current_workspace = current.FindString("workspace_id");
  const auto* saved_binding = saved.FindDict("binding");
  const auto* current_binding = current.FindDict("binding");
  const auto* saved_profile = saved.FindDict("profile");
  const auto* current_profile = current.FindDict("profile");
  const auto* saved_id = saved_profile ? saved_profile->FindString("id") : nullptr;
  const auto* current_id = current_profile ? current_profile->FindString("id") : nullptr;
  return saved_principal && !saved_principal->empty() && current_principal &&
         *saved_principal == *current_principal && saved_workspace &&
         !saved_workspace->empty() && current_workspace &&
         *saved_workspace == *current_workspace && saved_binding &&
         current_binding && *saved_binding == *current_binding && saved_id &&
         sync::IsValidSyncProfileId(*saved_id) && current_id &&
         *saved_id == *current_id &&
         current_profile->FindBool("confirmed").value_or(false);
}

bool CanResumePairedPlan(const base::DictValue& plan,
                         const base::ListValue& selection,
                         const base::DictValue& current_primary,
                         bool verified_code_present) {
  const auto requires_code = plan.FindBool("requires_verified_code");
  const auto* saved_selection = plan.FindList("selected_workspaces");
  const auto* saved_primary = plan.FindDict("primary_offer");
  const auto* saved_stamp = saved_primary ? saved_primary->FindString("pipe_stamp") : nullptr;
  const auto* current_stamp = current_primary.FindString("pipe_stamp");
  return saved_stamp && current_stamp &&
         SamePairedPipeStamp(*saved_stamp, *current_stamp) && requires_code && (!*requires_code || verified_code_present) &&
         saved_selection && *saved_selection == selection && saved_primary &&
         SameConfirmedPairedOffer(*saved_primary, current_primary);
}

base::ListValue MarkJoinWorkspacesPaired(
    base::ListValue rows,
    const std::vector<std::string>& paired_workspace_ids) {
  base::ListValue choices;
  for (const auto& row : rows) {
    const auto* choice = row.GetIfDict();
    if (!choice) {
      continue;
    }
    const auto* id = choice->FindString("workspaceId");
    const bool paired =
        id && std::ranges::find(paired_workspace_ids, *id) !=
                  paired_workspace_ids.end();
    auto copy = choice->Clone();
    copy.Set("paired", paired);
    choices.Append(std::move(copy));
  }
  return choices;
}

std::optional<std::vector<base::DictValue>> DeduplicatePairedOffersBySignInSet(
    std::vector<base::DictValue> offers) {
  if (offers.empty()) {
    return std::nullopt;
  }
  std::string principal;
  std::map<std::string, size_t> index_by_set;
  std::vector<base::DictValue> deduplicated;
  for (auto& offer : offers) {
    const auto* offer_principal = offer.FindString("principal");
    const auto* workspace = offer.FindString("workspace_id");
    const auto* binding = offer.FindDict("binding");
    const auto* set = binding ? binding->FindString("sign_in_set") : nullptr;
    const auto* slot = offer.FindDict("profile");
    const auto* id = slot ? slot->FindString("id") : nullptr;
    if (!offer_principal || offer_principal->empty() ||
        offer_principal->find('/') != std::string::npos || !workspace ||
        !set || set->empty() || set->find('/') != std::string::npos || !id ||
        !sync::IsValidSyncProfileId(*id) ||
        !slot->FindBool("confirmed").value_or(false)) {
      return std::nullopt;
    }
    if (principal.empty()) {
      principal = *offer_principal;
    } else if (principal != *offer_principal) {
      return std::nullopt;
    }
    const auto it = index_by_set.find(*set);
    if (it != index_by_set.end()) {
      const auto& existing = deduplicated[it->second];
      const auto* existing_id =
          existing.FindDict("profile")->FindString("id");
      if (*existing_id != *id || *existing.FindDict("binding") != *binding) {
        return std::nullopt;
      }
      continue;
    }
    index_by_set.emplace(*set, deduplicated.size());
    deduplicated.push_back(std::move(offer));
  }
  return deduplicated;
}

}  // namespace magican::welcome
