// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/lane_registry.h"

#include <algorithm>
#include <ranges>
#include <utility>

#include "base/check_op.h"
#include "base/containers/span.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "crypto/secure_util.h"

namespace magican::automation {

namespace {

constexpr size_t kTokenBytes = 32;

std::string MintToken() {
  return base::HexEncodeLower(base::RandBytesAsVector(kTokenBytes));
}

bool TokensEqual(std::string_view a, std::string_view b) {
  return a.size() == b.size() &&
         crypto::SecureMemEqual(base::as_byte_span(a), base::as_byte_span(b));
}

}  // namespace

LaneRegistry::Lane::Lane() = default;
LaneRegistry::Lane::Lane(const Lane&) = default;
LaneRegistry::Lane& LaneRegistry::Lane::operator=(const Lane&) = default;
LaneRegistry::Lane::~Lane() = default;

LaneRegistry::CloseResult::CloseResult() = default;
LaneRegistry::CloseResult::CloseResult(const CloseResult&) = default;
LaneRegistry::CloseResult& LaneRegistry::CloseResult::operator=(
    const CloseResult&) = default;
LaneRegistry::CloseResult::~CloseResult() = default;

LaneRegistry::LaneRegistry() = default;
LaneRegistry::~LaneRegistry() = default;

LaneRegistry::Lane* LaneRegistry::FindLane(const std::string& lane) {
  auto it = lanes_.find(lane);
  return it == lanes_.end() ? nullptr : &it->second;
}

const LaneRegistry::Lane* LaneRegistry::FindLane(
    const std::string& lane) const {
  auto it = lanes_.find(lane);
  return it == lanes_.end() ? nullptr : &it->second;
}

bool LaneRegistry::Own(const std::string& lane, TabKey tab) {
  return OwnWithControl(lane, tab, Control::kAgent);
}

bool LaneRegistry::OwnWithControl(const std::string& lane,
                                  TabKey tab,
                                  Control control) {
  // A tab belongs to one lane at most.
  if (std::optional<std::string> current = LaneOf(tab);
      current && *current != lane) {
    return false;
  }
  if (lanes_[lane].owned.insert(tab).second) {
    control_.emplace(tab, control);
    observers_.NotifyTabLaneChanged(tab, lane);
  }
  return true;
}

bool LaneRegistry::Bind(const std::string& lane, TabKey tab) {
  if (std::optional<std::string> current = LaneOf(tab);
      current && *current != lane) {
    return false;
  }
  Lane& state = lanes_[lane];
  state.bound = tab;
  state.bound_ever.insert(tab);
  const bool joined = state.owned.insert(tab).second;
  control_.emplace(tab, Control::kAgent);
  if (joined) {
    observers_.NotifyTabLaneChanged(tab, lane);
  }
  return true;
}

std::optional<std::string> LaneRegistry::ClaimPopup(
    TabKey opener,
    TabKey popup,
    std::string_view target_id,
    std::string_view opener_target_id,
    uint64_t observed_sequence) {
  std::optional<std::string> lane = LaneOf(opener);
  if (!lane || LaneOf(popup)) {
    return std::nullopt;
  }
  // The opener edge a sign-in viewer walks. Fail closed past 8 edges.
  // The target id is the one granted to that viewer; a later contents
  // swap keeps the handle and must not stay visible. A sequence reserved
  // when the popup was first seen stays that sequence, so a claim deferred
  // until after hello does not move in front of the watermark.
  uint64_t sequence = observed_sequence;
  if (sequence == 0) {
    sequence = ++popup_seq_;
  } else if (sequence > popup_seq_) {
    popup_seq_ = sequence;
  }
  popup_openers_.insert_or_assign(
      popup, PopupEdge{opener, sequence, std::string(target_id),
                       std::string(opener_target_id)});
  // Publish the inherited restriction with ownership, before any observer
  // reads the new tab's driver.
  OwnWithControl(*lane, popup, GetControl(opener).value_or(Control::kAgent));
  return lane;
}

uint64_t LaneRegistry::ReservePopupSequence() {
  return ++popup_seq_;
}

void LaneRegistry::DropPopupEdgesBeneath(TabKey opener) {
  std::vector<TabKey> dropping;
  for (const auto& entry : popup_openers_) {
    const TabKey popup = entry.first;
    TabKey current = popup;
    for (int hop = 0; hop < 8; ++hop) {
      const auto it = popup_openers_.find(current);
      if (it == popup_openers_.end()) {
        break;
      }
      if (it->second.opener == opener) {
        dropping.push_back(popup);
        break;
      }
      current = it->second.opener;
    }
  }
  for (TabKey popup : dropping) {
    popup_openers_.erase(popup);
  }
}

void LaneRegistry::DropTab(TabKey tab) {
  // At most one lane owns the tab (Own and Bind are exclusive).
  bool left_lane = false;
  for (auto it = lanes_.begin(); it != lanes_.end();) {
    Lane& lane = it->second;
    if (lane.owned.erase(tab) > 0) {
      left_lane = true;
    }
    lane.bound_ever.erase(tab);
    if (lane.bound == tab) {
      lane.bound.reset();
    }
    // A lane with no tabs and no connection is gone.
    if (lane.owned.empty() && lane.live_connections == 0) {
      it = lanes_.erase(it);
    } else {
      ++it;
    }
  }
  control_.erase(tab);
  popup_openers_.erase(tab);
  // Told once the registry is consistent again.
  // The lane's pushed status stays: only Magician's closeLane ends the run
  // (contract v1 §4.5, amendment 3).
  if (left_lane) {
    observers_.NotifyTabLaneChanged(tab, std::nullopt);
  }
}

bool LaneRegistry::Rekey(TabKey from, TabKey to) {
  if (from == 0 || to == 0 || from == to || LaneOf(to)) {
    return false;
  }
  const std::optional<std::string> lane = LaneOf(from);
  if (!lane) {
    return false;
  }
  Lane& state = lanes_[*lane];
  state.owned.erase(from);
  state.owned.insert(to);
  if (state.bound_ever.erase(from) > 0) {
    state.bound_ever.insert(to);
  }
  if (state.bound == from) {
    state.bound = to;
  }
  if (auto control = control_.extract(from)) {
    control.key() = to;
    control_.insert(std::move(control));
  }
  if (auto edge = popup_openers_.extract(from)) {
    edge.key() = to;
    popup_openers_.insert(std::move(edge));
  }
  for (auto& [popup, edge] : popup_openers_) {
    if (edge.opener == from) {
      edge.opener = to;
    }
  }
  // Told once the registry is consistent again, in the order a close and a
  // claim would tell it.
  observers_.NotifyTabLaneChanged(from, std::nullopt);
  observers_.NotifyTabLaneChanged(to, *lane);
  return true;
}

bool LaneRegistry::IsOwned(const std::string& lane, TabKey tab) const {
  const Lane* state = FindLane(lane);
  return state && state->owned.contains(tab);
}

std::vector<TabKey> LaneRegistry::OwnedTabs(const std::string& lane) const {
  const Lane* state = FindLane(lane);
  if (!state) {
    return {};
  }
  return std::vector<TabKey>(state->owned.begin(), state->owned.end());
}

std::optional<TabKey> LaneRegistry::BoundTab(const std::string& lane) const {
  const Lane* state = FindLane(lane);
  return state ? state->bound : std::nullopt;
}

std::optional<std::string> LaneRegistry::LaneOf(TabKey tab) const {
  for (const auto& [name, lane] : lanes_) {
    if (lane.owned.contains(tab)) {
      return name;
    }
  }
  return std::nullopt;
}

void LaneRegistry::AddConnection(const std::string& lane) {
  const int live = ++lanes_[lane].live_connections;
  observers_.NotifyConnectionsChanged(lane, live);
}

int LaneRegistry::RemoveConnection(const std::string& lane) {
  Lane* state = FindLane(lane);
  if (!state) {
    return 0;
  }
  DCHECK_GT(state->live_connections, 0);
  state->live_connections = std::max(0, state->live_connections - 1);
  const int left = state->live_connections;
  if (left == 0 && state->owned.empty()) {
    lanes_.erase(lane);
  }
  observers_.NotifyConnectionsChanged(lane, left);
  return left;
}

int LaneRegistry::LiveConnections(const std::string& lane) const {
  const Lane* state = FindLane(lane);
  return state ? state->live_connections : 0;
}

std::optional<Control> LaneRegistry::GetControl(TabKey tab) const {
  auto it = control_.find(tab);
  if (it == control_.end()) {
    return std::nullopt;
  }
  return it->second;
}

void LaneRegistry::SetControl(TabKey tab, Control control) {
  const auto owned = control_.find(tab);
  if (owned != control_.end() && owned->second != control) {
    owned->second = control;
    observers_.NotifyTabControlChanged(tab);
  }
}

void LaneRegistry::AddSite(TabKey tab, std::string site) {
  for (auto& [name, lane] : lanes_) {
    if (lane.owned.contains(tab)) {
      lane.sites.insert(std::move(site));
      return;
    }
  }
}

std::set<std::string> LaneRegistry::SitesOf(const std::string& lane) const {
  const Lane* state = FindLane(lane);
  return state ? state->sites : std::set<std::string>();
}

LaneRegistry::CloseResult LaneRegistry::CloseLane(
    const std::string& lane,
    bool keep_tabs,
    base::RepeatingCallback<bool(TabKey)> may_close) {
  CloseResult result;
  Lane* state = FindLane(lane);
  if (!state) {
    return result;
  }
  result.bound_tab = state->bound;
  result.owned.assign(state->owned.begin(), state->owned.end());
  std::set<TabKey> closing;
  if (!keep_tabs) {
    for (TabKey tab : state->owned) {
      // The bound owner tab and any tab the user holds stay open: closing
      // is a write the user-control gate refuses (spec G3).
      if (!state->bound_ever.contains(tab) &&
          GetControl(tab) != Control::kUser &&
          (!may_close || may_close.Run(tab))) {
        result.to_close.push_back(tab);
        closing.insert(tab);
      }
    }
  }
  // Tabs handed to the user leave the lane now. Tabs to close stay owned
  // until the caller drops them, so a close that could not be requested can
  // be retried (spec O10, cdp_proxy.rs:745-817 retains ownership on
  // failure).
  std::vector<TabKey> leaving;
  for (TabKey tab : state->owned) {
    if (!closing.contains(tab)) {
      control_.erase(tab);
      popup_openers_.erase(tab);
      leaving.push_back(tab);
    }
  }
  state->owned = std::move(closing);
  state->bound.reset();
  state->bound_ever.clear();
  state->sites.clear();
  if (state->live_connections == 0 && state->owned.empty()) {
    lanes_.erase(lane);
  }
  // `state` may be gone from here on. Tabs still to close leave the lane
  // when they are dropped. The pushed status is the caller's: only a
  // control connection's closeLane clears it (contract v1 §4.4).
  for (TabKey tab : leaving) {
    observers_.NotifyTabLaneChanged(tab, std::nullopt);
  }
  return result;
}

std::string LaneRegistry::GrantLane(const std::string& lane) {
  revoked_lanes_.erase(lane);
  const bool reopening = ended_runs_.erase(lane) != 0;
  auto [it, inserted] = lane_tokens_.try_emplace(lane);
  if (inserted) {
    it->second = MintToken();
    // A refresh of a live grant keeps the generation. Only a new token
    // moves it, so a fill or viewer of the previous grant stays dead.
    AdvanceGrantGeneration(lane);
  }
  if (inserted || reopening) {
    observers_.NotifyLaneRunOpened(lane);
  }
  if (inserted || reopening) {
    observers_.NotifyLaneRunOpened(lane);
  }
  return it->second;
}

std::string LaneRegistry::BindWorkActionReceipts(
    const std::string& lane,
    const std::string& execution_id,
    bool fresh_grant,
    bool tape_enabled,
    base::RepeatingCallback<void(const base::DictValue&)> send) {
  const auto current = work_action_receipt_sinks_.find(lane);
  if (!fresh_grant &&
      (current == work_action_receipt_sinks_.end() ||
       current->second.execution_id != execution_id)) {
    // The existing capability may be returned to this caller for an
    // ordinary lane refresh. With two claimed executions, it proves
    // neither receipt owner until the lane receives a new token.
    ClearWorkActionReceipts(lane);
    return {};
  }

  std::string epoch = MintToken();
  work_action_receipt_sinks_.insert_or_assign(
      lane, WorkActionReceiptSink{execution_id, epoch, std::move(send),
                                  tape_enabled, std::nullopt});
  return epoch;
}

void LaneRegistry::ClearWorkActionReceipts(const std::string& lane) {
  work_action_receipt_sinks_.erase(lane);
}

std::string LaneRegistry::WorkActionReceiptEpoch(const std::string& lane) const {
  const auto binding = work_action_receipt_sinks_.find(lane);
  return binding == work_action_receipt_sinks_.end()
             ? std::string()
             : binding->second.epoch;
}

bool LaneRegistry::WorkActionExecutionMatches(
    const std::string& lane,
    std::string_view execution_id) const {
  const auto binding = work_action_receipt_sinks_.find(lane);
  return binding != work_action_receipt_sinks_.end() &&
         binding->second.execution_id == execution_id;
}

void LaneRegistry::SendWorkActionReceipt(const LaneCommand& command) {
  const auto binding = work_action_receipt_sinks_.find(command.lane);
  if (binding == work_action_receipt_sinks_.end() ||
      binding->second.epoch != command.work_receipt_epoch) {
    return;
  }

  base::DictValue params;
  params.Set("lane", command.lane);
  params.Set("executionId", binding->second.execution_id);
  params.Set("epoch", binding->second.epoch);
  params.Set("receiptId", base::NumberToString(command.command_id));
  params.Set("action", command.work_action);
  if (auto& tape_action = binding->second.tape_action;
      tape_action && tape_action->receipt_id == command.command_id &&
      tape_action->tab == command.tab && IsOwned(command.lane, command.tab) &&
      GetControl(command.tab) == Control::kAgent) {
    tape_action->completed = true;
    params.Set("tapeTargetId", tape_action->target_id);
  }
  auto send = binding->second.send;
  send.Run(params);
}

bool LaneRegistry::BeginTapeWorkAction(const LaneCommand& command,
                                       const std::string& target_id) {
  auto binding = work_action_receipt_sinks_.find(command.lane);
  if (binding != work_action_receipt_sinks_.end() &&
      binding->second.tape_enabled &&
      binding->second.epoch == command.work_receipt_epoch &&
      !target_id.empty() && target_id.size() <= 128) {
    binding->second.tape_action =
        TapeWorkAction{command.command_id,      command.tab,
                       target_id,               std::string(command.work_action),
                       false,                   std::nullopt,
                       std::nullopt,            std::nullopt,
                       std::nullopt,            {}};
    return true;
  }
  return false;
}

void LaneRegistry::InvalidateTapeWorkAction(const std::string& lane) {
  auto binding = work_action_receipt_sinks_.find(lane);
  if (binding != work_action_receipt_sinks_.end()) {
    binding->second.tape_action.reset();
  }
}

void LaneRegistry::InvalidateTapeWorkActionForTab(TabKey tab) {
  const auto lane = LaneOf(tab);
  if (!lane) {
    return;
  }
  auto binding = work_action_receipt_sinks_.find(*lane);
  if (binding != work_action_receipt_sinks_.end() &&
      binding->second.tape_action && binding->second.tape_action->tab == tab) {
    const auto& action = *binding->second.tape_action;
    if (action.pending_navigation &&
        action.pending_navigation->commit_succeeded &&
        action.pending_navigation->attempted_navigation_id ==
            action.pending_navigation->committed_navigation_id) {
      return;
    }
    binding->second.tape_action.reset();
  }
}

bool LaneRegistry::IsTapeWorkActionCurrent(const std::string& lane,
                                           std::string_view execution_id,
                                           TabKey tab,
                                           std::string_view target_id,
                                           int64_t receipt_id) const {
  const auto binding = work_action_receipt_sinks_.find(lane);
  if (binding == work_action_receipt_sinks_.end() ||
      binding->second.execution_id != execution_id) {
    return false;
  }
  const auto& action = binding->second.tape_action;
  return action && action->completed && action->receipt_id == receipt_id &&
         action->tab == tab && action->target_id == target_id;
}

void LaneRegistry::NoteTapeButton(
    const std::string& lane,
    TabKey tab,
    int64_t receipt_id,
    std::optional<std::string> name,
    base::RepeatingCallback<bool()> document_current) {
  const auto binding = work_action_receipt_sinks_.find(lane);
  if (binding == work_action_receipt_sinks_.end()) {
    return;
  }
  auto& action = binding->second.tape_action;
  if (!action || action->completed || action->receipt_id != receipt_id ||
      action->tab != tab || !IsOwned(lane, tab) ||
      GetControl(tab) != Control::kAgent || !document_current.Run()) {
    return;
  }
  action->button = TapeButton{std::move(name), std::move(document_current)};
}

const LaneRegistry::TapeButton* LaneRegistry::ReadTapeButton(
    const std::string& lane,
    std::string_view execution_id,
    TabKey tab,
    std::string_view target_id,
    int64_t receipt_id) const {
  if (!IsTapeWorkActionCurrent(lane, execution_id, tab, target_id,
                               receipt_id)) {
    return nullptr;
  }
  const auto& button = work_action_receipt_sinks_.at(lane).tape_action->button;
  return button && button->document_current.Run() ? &*button : nullptr;
}

bool LaneRegistry::NoteTapePointerRelease(
    const LaneCommand& command,
    base::UnguessableToken token,
    base::RepeatingCallback<bool()> document_current) {
  const auto binding = work_action_receipt_sinks_.find(command.lane);
  if (binding == work_action_receipt_sinks_.end() ||
      binding->second.epoch != command.work_receipt_epoch) {
    return false;
  }
  auto& action = binding->second.tape_action;
  if (!action || action->completed || action->pointer_release ||
      action->receipt_id != command.command_id || action->tab != command.tab ||
      !IsOwned(command.lane, command.tab) ||
      GetControl(command.tab) != Control::kAgent || !document_current.Run()) {
    return false;
  }
  action->pointer_release =
      TapePointerRelease{token, std::move(document_current)};
  return true;
}

base::UnguessableToken LaneRegistry::ReadTapePointerRelease(
    const std::string& lane,
    std::string_view execution_id,
    TabKey tab,
    std::string_view target_id,
    int64_t receipt_id) const {
  if (!IsTapeWorkActionCurrent(lane, execution_id, tab, target_id,
                               receipt_id)) {
    return {};
  }
  const auto& witness =
      work_action_receipt_sinks_.at(lane).tape_action->pointer_release;
  return witness && witness->document_current.Run() ? witness->token
                                                    : base::UnguessableToken();
}

void LaneRegistry::NoteTapeWitness(
    const std::string& lane,
    TabKey tab,
    int64_t receipt_id,
    std::string role,
    std::optional<std::string> name,
    base::RepeatingCallback<bool()> document_current) {
  const auto binding = work_action_receipt_sinks_.find(lane);
  if (binding == work_action_receipt_sinks_.end()) {
    return;
  }
  auto& action = binding->second.tape_action;
  if (!action || action->receipt_id != receipt_id || action->tab != tab ||
      !IsOwned(lane, tab) || GetControl(tab) != Control::kAgent ||
      !document_current.Run()) {
    return;
  }
  action->witness =
      TapeWitness{std::move(role), std::move(name), std::move(document_current)};
}

const LaneRegistry::TapeWitness* LaneRegistry::ReadTapeWitness(
    const std::string& lane,
    std::string_view execution_id,
    TabKey tab,
    std::string_view target_id,
    int64_t receipt_id) const {
  if (!IsTapeWorkActionCurrent(lane, execution_id, tab, target_id,
                               receipt_id)) {
    return nullptr;
  }
  const auto& witness = work_action_receipt_sinks_.at(lane).tape_action->witness;
  return witness && witness->document_current.Run() ? &*witness : nullptr;
}

std::string_view LaneRegistry::ReadTapeWorkActionKind(
    const std::string& lane,
    std::string_view execution_id,
    TabKey tab,
    std::string_view target_id,
    int64_t receipt_id) const {
  if (!IsTapeWorkActionCurrent(lane, execution_id, tab, target_id,
                               receipt_id)) {
    return {};
  }
  return work_action_receipt_sinks_.at(lane).tape_action->work_action;
}

void LaneRegistry::NoteTapeNavigation(const LaneCommand& command,
                                      const GURL& expected_url,
                                      int64_t prior_navigation_id) {
  const auto binding = work_action_receipt_sinks_.find(command.lane);
  if (binding == work_action_receipt_sinks_.end() ||
      binding->second.epoch != command.work_receipt_epoch) {
    return;
  }
  auto& action = binding->second.tape_action;
  if (!action || action->completed ||
      action->receipt_id != command.command_id ||
      action->tab != command.tab ||
      action->work_action != "navigate") {
    return;
  }
  action->pending_navigation =
      TapePendingNavigation{expected_url, prior_navigation_id};
}

void LaneRegistry::NoteTapeAdmissionPin(
    const LaneCommand& command,
    base::RepeatingCallback<bool()> document_current) {
  const auto binding = work_action_receipt_sinks_.find(command.lane);
  if (binding == work_action_receipt_sinks_.end() ||
      binding->second.epoch != command.work_receipt_epoch) {
    return;
  }
  auto& action = binding->second.tape_action;
  if (!action || action->completed ||
      action->receipt_id != command.command_id ||
      action->tab != command.tab || !IsOwned(command.lane, command.tab) ||
      GetControl(command.tab) != Control::kAgent ||
      !document_current.Run()) {
    return;
  }
  action->admission_pin = std::move(document_current);
}

void LaneRegistry::ConfirmTapeAdmissionWitness(
    const LaneCommand& command) {
  const auto binding = work_action_receipt_sinks_.find(command.lane);
  if (binding == work_action_receipt_sinks_.end()) {
    return;
  }
  auto& action = binding->second.tape_action;
  if (!action || action->receipt_id != command.command_id ||
      action->tab != command.tab || !action->admission_pin ||
      !action->admission_pin.Run()) {
    return;
  }
  action->witness =
      TapeWitness{"document", std::nullopt, action->admission_pin};
}

void LaneRegistry::NoteTapeNavigationStarted(
    TabKey tab,
    int64_t navigation_id,
    const base::UnguessableToken& loader_id) {
  const auto lane = LaneOf(tab);
  if (!lane) {
    return;
  }
  const auto binding = work_action_receipt_sinks_.find(*lane);
  if (binding == work_action_receipt_sinks_.end() ||
      !binding->second.tape_action ||
      !binding->second.tape_action->pending_navigation) {
    return;
  }
  auto& pending = *binding->second.tape_action->pending_navigation;
  pending.attempted_navigation_id = navigation_id;
  pending.attempted_loader_id = loader_id;
  pending.committed_navigation_id.reset();
  pending.committed_loader_id = {};
  pending.committed_url = GURL();
  pending.commit_succeeded = false;
  pending.committed_document_current.Reset();
}

void LaneRegistry::NoteTapeNavigationCommitted(
    TabKey tab,
    int64_t navigation_id,
    const GURL& url,
    bool succeeded,
    const base::UnguessableToken& loader_id,
    base::RepeatingCallback<bool()> committed_document_current) {
  const auto lane = LaneOf(tab);
  if (!lane) {
    return;
  }
  const auto binding = work_action_receipt_sinks_.find(*lane);
  if (binding == work_action_receipt_sinks_.end() ||
      !binding->second.tape_action ||
      !binding->second.tape_action->pending_navigation) {
    return;
  }
  auto& pending = *binding->second.tape_action->pending_navigation;
  if (pending.attempted_navigation_id == navigation_id) {
    pending.committed_navigation_id = navigation_id;
    pending.committed_loader_id = loader_id;
    pending.committed_url = url;
    pending.commit_succeeded = succeeded;
    pending.committed_document_current =
        std::move(committed_document_current);
  }
}

bool LaneRegistry::HasTapeNavigationCommitted(
    const LaneCommand& command) const {
  const auto binding = work_action_receipt_sinks_.find(command.lane);
  if (binding == work_action_receipt_sinks_.end() ||
      !binding->second.tape_action ||
      binding->second.tape_action->receipt_id != command.command_id ||
      !binding->second.tape_action->pending_navigation) {
    return false;
  }
  const auto& pending = *binding->second.tape_action->pending_navigation;
  return pending.commit_succeeded &&
         pending.attempted_navigation_id == pending.committed_navigation_id &&
         pending.committed_document_current &&
         pending.committed_document_current.Run();
}

bool LaneRegistry::ConfirmTapeNavigation(
    const LaneCommand& command,
    const std::optional<base::UnguessableToken>& loader_id,
    bool require_loader_id) {
  const auto binding = work_action_receipt_sinks_.find(command.lane);
  if (binding == work_action_receipt_sinks_.end() ||
      !binding->second.tape_action ||
      binding->second.tape_action->receipt_id != command.command_id ||
      !binding->second.tape_action->pending_navigation ||
      !IsOwned(command.lane, command.tab) ||
      GetControl(command.tab) != Control::kAgent) {
    return false;
  }
  auto& action = *binding->second.tape_action;
  auto& pending = *action.pending_navigation;
  const bool loader_matches =
      (!require_loader_id && !loader_id) ||
      (loader_id && !loader_id->is_empty() &&
       pending.attempted_loader_id == *loader_id &&
       pending.committed_loader_id == *loader_id);
  const bool matches =
      loader_matches && pending.commit_succeeded &&
      pending.attempted_navigation_id &&
      pending.attempted_navigation_id == pending.committed_navigation_id &&
      !pending.committed_url.is_empty() &&
      pending.committed_document_current &&
      pending.committed_document_current.Run() &&
      (pending.expected_url.is_valid()
           ? pending.committed_url == pending.expected_url
           : *pending.committed_navigation_id != pending.prior_navigation_id);
  if (matches) {
    action.witness = TapeWitness{
        "document", std::nullopt,
        std::move(pending.committed_document_current)};
  }
  action.pending_navigation.reset();
  return matches;
}

void LaneRegistry::CancelTapeNavigation(const LaneCommand& command) {
  const auto binding = work_action_receipt_sinks_.find(command.lane);
  if (binding == work_action_receipt_sinks_.end() ||
      !binding->second.tape_action ||
      binding->second.tape_action->receipt_id != command.command_id) {
    return;
  }
  binding->second.tape_action.reset();
}

bool LaneRegistry::RevokeLane(const std::string& lane) {
  ClearWorkActionReceipts(lane);
  revoked_lanes_.insert(lane);
  ended_runs_.erase(lane);
  if (lane_tokens_.erase(lane) == 0) {
    return false;
  }
  AdvanceGrantGeneration(lane);
  observers_.NotifyLaneRevoked(lane);
  return true;
}

uint64_t LaneRegistry::GrantGeneration(const std::string& lane) const {
  const auto it = grant_generation_.find(lane);
  if (it == grant_generation_.end()) {
    return 0;
  }
  return it->second;
}

void LaneRegistry::AdvanceGrantGeneration(const std::string& lane) {
  live_guards_.erase(lane);
  ++grant_generation_[lane];
}

bool LaneRegistry::ArmLiveGuard(const std::string& lane, LiveGuard guard) {
  return IsGranted(lane) && RunIsOpen(lane) && IsOwned(lane, guard.tab) &&
         GetControl(guard.tab) == Control::kAgent &&
         live_guards_.try_emplace(lane, std::move(guard)).second;
}

LaneRegistry::LiveGuard* LaneRegistry::GetLiveGuard(const std::string& lane) {
  auto it = live_guards_.find(lane);
  return it == live_guards_.end() ? nullptr : &it->second;
}

bool LaneRegistry::FinishLiveGuard(const std::string& lane,
                                   const std::string& id) {
  auto* guard = GetLiveGuard(lane);
  if (!guard || guard->id != id) {
    return false;
  }
  live_guards_.erase(lane);
  return true;
}

void LaneRegistry::EndRun(const std::string& lane, bool keep_tabs) {
  ClearWorkActionReceipts(lane);
  if (ended_runs_.try_emplace(lane, keep_tabs).second) {
    observers_.NotifyLaneRunEnded(lane);
  }
}

LaneAdmission LaneRegistry::AdmitLane(const std::string& lane,
                                      const std::string* token) const {
  if (revoked_lanes_.contains(lane)) {
    return LaneAdmission::kRefused;
  }
  auto it = lane_tokens_.find(lane);
  if (it == lane_tokens_.end()) {
    // A lane Magician never granted admits nobody, token or not (the token
    // flip, P1 exit G2).
    return LaneAdmission::kRefused;
  }
  return token && TokensEqual(*token, it->second) ? LaneAdmission::kTokenValid
                                                  : LaneAdmission::kRefused;
}

std::string LaneRegistry::GrantFill(
    const std::string& lane,
    const std::optional<std::string>& target_id,
    base::TimeTicks now) {
  if (!IsGranted(lane)) {
    return std::string();
  }
  std::erase_if(fill_grants_, [now](const FillGrant& grant) {
    return grant.expires <= now;
  });
  if (fill_grants_.size() >= kMaxFillGrants) {
    fill_grants_.erase(fill_grants_.begin());
  }
  FillGrant grant;
  grant.token = MintToken();
  grant.lane = lane;
  grant.target_id = target_id;
  grant.expires = now + kFillGrantLifetime;
  fill_grants_.push_back(std::move(grant));
  return fill_grants_.back().token;
}

std::optional<FillMatch> LaneRegistry::PeekFill(const std::string& lane,
                                                std::string_view token,
                                                base::TimeTicks now) const {
  for (const FillGrant& grant : fill_grants_) {
    if (grant.expires <= now || !TokensEqual(token, grant.token)) {
      continue;
    }
    if (grant.lane != lane) {
      return std::nullopt;
    }
    FillMatch match;
    match.role = grant.target_id ? FillRole::kViewer : FillRole::kFill;
    if (grant.target_id) {
      match.target_id = *grant.target_id;
    }
    return match;
  }
  return std::nullopt;
}

bool LaneRegistry::ConsumeFill(const std::string& lane,
                               std::string_view token,
                               base::TimeTicks now) {
  for (auto it = fill_grants_.begin(); it != fill_grants_.end(); ++it) {
    if (it->expires <= now || !TokensEqual(token, it->token)) {
      continue;
    }
    if (it->lane != lane) {
      return false;
    }
    fill_grants_.erase(it);
    return true;
  }
  return false;
}

void LaneRegistry::DropFillGrants(const std::string& lane) {
  std::erase_if(fill_grants_, [&lane](const FillGrant& grant) {
    return grant.lane == lane;
  });
}

bool LaneRegistry::OpenedFrom(TabKey root, TabKey tab, uint64_t after) const {
  if (tab == root) {
    return true;
  }
  constexpr int kMaxPopupEdges = 8;
  TabKey current = tab;
  for (int hop = 0; hop < kMaxPopupEdges; ++hop) {
    const auto it = popup_openers_.find(current);
    if (it == popup_openers_.end() || it->second.sequence <= after) {
      return false;
    }
    current = it->second.opener;
    if (current == root) {
      return true;
    }
  }
  return false;
}

bool LaneRegistry::PopupTargetMatches(TabKey tab,
                                      std::string_view target_id) const {
  const auto it = popup_openers_.find(tab);
  if (it == popup_openers_.end() || it->second.target_id.empty() ||
      target_id.empty()) {
    return false;
  }
  return it->second.target_id == target_id;
}

std::optional<TabKey> LaneRegistry::PopupOpener(TabKey tab) const {
  const auto it = popup_openers_.find(tab);
  if (it == popup_openers_.end()) {
    return std::nullopt;
  }
  return it->second.opener;
}

std::optional<uint64_t> LaneRegistry::PopupClaimSequence(TabKey tab) const {
  const auto it = popup_openers_.find(tab);
  if (it == popup_openers_.end() || it->second.sequence == 0) {
    return std::nullopt;
  }
  return it->second.sequence;
}

bool LaneRegistry::PopupOpenerMatches(
    TabKey tab,
    std::string_view opener_target_id) const {
  const auto it = popup_openers_.find(tab);
  if (it == popup_openers_.end() || it->second.opener_target_id.empty() ||
      opener_target_id.empty()) {
    return false;
  }
  return it->second.opener_target_id == opener_target_id;
}

}  // namespace magican::automation
