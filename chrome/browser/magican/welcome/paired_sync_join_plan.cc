// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/paired_sync_join_plan.h"

#include <algorithm>
#include <map>
#include <ranges>
#include <utility>

#include "chrome/browser/magican/sync/magican_sync_prefs.h"

namespace magican::welcome {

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
