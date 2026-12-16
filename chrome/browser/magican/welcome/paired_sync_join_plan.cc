// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/paired_sync_join_plan.h"

#include <algorithm>
#include <map>
#include <ranges>
#include <set>
#include <utility>

#include "base/strings/string_util.h"
#include "base/uuid.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"

namespace magican::welcome {

bool IsValidPairedPipeStamp(std::string_view stamp) {
  return stamp.size() == 64 &&
         base::ContainsOnlyChars(stamp, "0123456789abcdef");
}

bool SamePairedPipeStamp(std::string_view saved, std::string_view current) {
  return IsValidPairedPipeStamp(saved) && saved == current;
}

bool SamePairedLocalSet(const base::DictValue& left,
                        const base::DictValue& right) {
  const auto* lp = left.FindString("principal");
  const auto* rp = right.FindString("principal");
  const auto* lb = left.FindDict("binding");
  const auto* rb = right.FindDict("binding");
  const auto* ls = lb ? lb->FindString("sign_in_set") : nullptr;
  const auto* rs = rb ? rb->FindString("sign_in_set") : nullptr;
  const auto* lprofile = left.FindDict("profile");
  const auto* rprofile = right.FindDict("profile");
  const auto* li = lprofile ? lprofile->FindString("id") : nullptr;
  const auto* ri = rprofile ? rprofile->FindString("id") : nullptr;
  return lp && rp && !lp->empty() && *lp == *rp && ls && rs &&
         !ls->empty() && *ls == *rs && li && ri &&
         sync::IsValidSyncProfileId(*li) && *li == *ri;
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
  auto unique_ids = [](const base::ListValue& items) -> std::optional<std::set<std::string>> {
    std::set<std::string> ids;
    for (const auto& item : items) {
      const auto* value = item.GetIfString();
      if (!value || value->empty() || !ids.insert(*value).second)
        return std::nullopt;
    }
    return ids;
  };
  const auto saved_ids = saved_selection ? unique_ids(*saved_selection) : std::nullopt;
  const auto current_ids = unique_ids(selection);
  return saved_stamp && current_stamp &&
         SamePairedPipeStamp(*saved_stamp, *current_stamp) && requires_code && (!*requires_code || verified_code_present) &&
         saved_ids && current_ids && !saved_ids->empty() && *saved_ids == *current_ids && saved_primary &&
         SameConfirmedPairedOffer(*saved_primary, current_primary);
}

bool PairedJoinNeedsRestart(bool secondary_restart, bool primary_restart) {
  return secondary_restart || primary_restart;
}

bool ValidatePairedRecoveryRows(const base::DictValue& plan,
                                const base::ListValue& selection) {
  const auto* rows = plan.FindList("attempts");
  const auto* primary = plan.FindDict("primary_offer");
  const auto* modes = plan.FindDict("set_modes");
  const auto* choices = plan.FindDict("bookmark_choices");
  if (!rows || !primary || !modes || !choices || selection.empty() || selection.size() > 64 ||
      rows->size() != selection.size())
    return false;
  std::set<std::string> selected, workspaces, ids, sets;
  for (const auto& item : selection) {
    const auto* value = item.GetIfString();
    if (!value || value->empty() || !selected.insert(*value).second)
      return false;
  }
  size_t primary_count = 0;
  std::optional<std::string> installation;
  std::optional<std::string> origin_scope;
  std::vector<base::DictValue> offers;
  for (const auto& value : *rows) {
    const auto* row = value.GetIfDict();
    const auto* id = row ? row->FindString("attempt_id") : nullptr;
    const auto* workspace = row ? row->FindString("workspace") : nullptr;
    const auto* principal = row ? row->FindString("principal") : nullptr;
    const auto* origin = row ? row->FindString("origin") : nullptr;
    const auto* sync_id = row ? row->FindString("sync_profile") : nullptr;
    const auto* binding = row ? row->FindDict("binding") : nullptr;
    const auto* stamp = row ? row->FindString("pipe_stamp") : nullptr;
    const auto* server = row ? row->FindString("server") : nullptr;
    const auto* peer = row ? row->FindString("peer") : nullptr;
    const auto* device = row ? row->FindString("device") : nullptr;
    const auto* offer = row ? row->FindDict("offer") : nullptr;
    const auto* offer_profile = offer ? offer->FindDict("profile") : nullptr;
    const auto* offer_id = offer_profile ? offer_profile->FindString("id") : nullptr;
    const auto* offer_workspace = offer ? offer->FindString("workspace_id") : nullptr;
    const auto* offer_principal = offer ? offer->FindString("principal") : nullptr;
    const auto* offer_binding = offer ? offer->FindDict("binding") : nullptr;
    const auto* offer_stamp = offer ? offer->FindString("pipe_stamp") : nullptr;
    const auto primary_row = row ? row->FindBool("is_primary") : std::nullopt;
    if (!id || !base::Uuid::ParseLowercase(*id).is_valid() ||
        *id == "00000000-0000-0000-0000-000000000000" || !ids.insert(*id).second ||
        !workspace || !principal || principal->empty() || !origin || origin->empty() ||
        !offer_principal || *principal != *offer_principal || !selected.contains(*workspace) ||
        !workspaces.insert(*workspace).second || !sync_id || !binding ||
        !stamp || !IsValidPairedPipeStamp(*stamp) || !server || server->empty() ||
        !peer || peer->empty() || !device || device->empty() || !offer ||
        !offer_id || *offer_id != *sync_id || !offer_workspace ||
        *offer_workspace != *workspace || !offer_binding || *offer_binding != *binding ||
        !offer_stamp || *offer_stamp != *stamp || !primary_row ||
        !SameConfirmedPairedOffer(*offer, *offer))
      return false;
    if (*primary_row) {
      ++primary_count;
      if (!SameConfirmedPairedOffer(*offer, *primary))
        return false;
    }
    if ((installation && *installation != *server) ||
        (origin_scope && *origin_scope != *origin))
      return false;
    installation = *server;
    origin_scope = *origin;
    const auto* set = offer_binding->FindString("sign_in_set");
    if (!set || !modes->FindBool(*set))
      return false;
    sets.insert(*set);
    offers.push_back(offer->Clone());
  }
  for (const auto& entry : *choices) {
    const auto* choice = entry.second.GetIfString();
    if (!sets.contains(entry.first) || !modes->FindBool(entry.first).value_or(false) ||
        !choice || (*choice != "keep" && *choice != "replace"))
      return false;
  }
  const auto* primary_binding = primary->FindDict("binding");
  const auto* primary_set = primary_binding ? primary_binding->FindString("sign_in_set") : nullptr;
  const auto primary_mode = primary_set ? modes->FindBool(*primary_set) : std::nullopt;
  const auto primary_required = plan.FindBool("requires_verified_code");
  if (modes->size() != sets.size() || !primary_mode || !primary_required ||
      *primary_mode != *primary_required)
    return false;
  return primary_count == 1 && workspaces == selected &&
         ValidatePairedOffersBySignInSet(std::move(offers)).has_value();
}

bool IsSelectedPairedOffer(const base::DictValue& plan,
                           const base::DictValue& current) {
  const auto* rows = plan.FindList("attempts");
  const auto* current_stamp = current.FindString("pipe_stamp");
  return rows && current_stamp && std::ranges::any_of(*rows, [&](const auto& value) {
    const auto* row = value.GetIfDict();
    const auto* saved = row ? row->FindDict("offer") : nullptr;
    const auto* saved_stamp = row ? row->FindString("pipe_stamp") : nullptr;
    return saved && saved_stamp && SamePairedPipeStamp(*saved_stamp, *current_stamp) &&
           SameConfirmedPairedOffer(*saved, current);
  });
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

std::optional<std::vector<base::DictValue>> ValidatePairedOffersBySignInSet(
    std::vector<base::DictValue> offers) {
  if (offers.empty()) {
    return std::nullopt;
  }
  std::string principal;
  std::map<std::string, size_t> index_by_set;
  std::set<std::string> workspaces;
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
        !slot->FindBool("confirmed").value_or(false) ||
        !workspaces.insert(*workspace).second) {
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
      if (*existing_id != *id) {
        return std::nullopt;
      }
      // Different Workspaces in the same set retain their own generation,
      // pipe and receipt; only their eventual local target is shared.
      deduplicated.push_back(std::move(offer));
      continue;
    }
    index_by_set.emplace(*set, deduplicated.size());
    deduplicated.push_back(std::move(offer));
  }
  return deduplicated;
}

}  // namespace magican::welcome
