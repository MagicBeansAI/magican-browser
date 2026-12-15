// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_controller.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/ref_counted.h"
#include "base/task/sequenced_task_runner.h"
#include "base/uuid.h"
#include "chrome/browser/magican/automation/lane_registry.h"

namespace magican::wheel {
namespace {

using automation::Control;
using automation::ExecutionControlAction;
using automation::LaneRunStatus;
using automation::TabKey;

constexpr auto kResumeTimeout = base::Seconds(10);
constexpr auto kLessonClickInterval = base::Milliseconds(250);
constexpr auto kOriginalLessonTimeout = base::Seconds(2);
constexpr uint8_t kMaxPeerTakeoverRetries = 3;

bool IsActiveExecution(LaneRunStatus status) {
  return status == LaneRunStatus::kRunning ||
         status == LaneRunStatus::kWaitingChildren;
}

}  // namespace

struct WheelController::Entry : base::RefCounted<Entry> {
  bool available = false;
  bool user_hold = false;
  uint64_t run_epoch = 0;
  uint64_t document_generation = 0;
  WheelSnapshot snapshot;
  base::RepeatingCallbackList<void(WheelSnapshot)> changed;

 private:
  friend class base::RefCounted<Entry>;
  ~Entry() = default;
};

WheelController::Run::Run() = default;
WheelController::Run::~Run() = default;

void WheelController::Run::RetireExecution() {
  if (execution_id) {
    retired_executions.insert(std::move(*execution_id));
    execution_id.reset();
  }
  pause_request_id.reset();
  pause_needed = false;
  pause_sent = false;
  resume.reset();
  resume_timeout.Stop();
  abandoned_resumes.clear();
  repaused_on_running_hint = false;
  resume_required = false;
  needs_user = false;
  handoff = false;
  handoff_tab.reset();
  paused = false;
  terminal = false;
  peer_name.clear();
  peer_grant.reset();
  released_peer_grant.reset();
  peer_takeover.reset();
}

void WheelController::Run::RearmPause() {
  pause_needed = true;
  pause_sent = false;
  pause_request_id.reset();
}

WheelController::WheelController(automation::LaneRegistry& registry,
                                 SendControl send_control,
                                 FindHandoffTab find_handoff_tab,
                                 SendPeerGrantRelease send_peer_grant_release)
    : registry_(registry),
      send_control_(std::move(send_control)),
      find_handoff_tab_(std::move(find_handoff_tab)),
      send_peer_grant_release_(std::move(send_peer_grant_release)) {
  registry_->observers().AddStatusObserver(this);
}

WheelController::~WheelController() {
  registry_->observers().RemoveStatusObserver(this);
}

void WheelController::TabAvailable(TabKey tab) {
  GetOrCreateEntry(tab)->available = true;
  RefreshTab(tab);
  NotifyUpdates();
}

void WheelController::TabDocumentChanged(TabKey tab, bool replaced_contents) {
  InvalidateResumeForTab(tab);
  if (auto it = tabs_.find(tab); it != tabs_.end()) {
    ++it->second->document_generation;
  }
  if (lesson_scope_ && lesson_scope_->tab == tab) {
    ClearLessonTapeScope();
  }
  if (replaced_contents) {
    ClearHandoffForTab(tab);
  }
  RefreshTab(tab, /*invalidate_revision=*/true);
  NotifyUpdates();
}

void WheelController::TabClosed(TabKey tab) {
  auto it = tabs_.find(tab);
  if (it == tabs_.end()) {
    return;
  }
  if (lesson_scope_ && lesson_scope_->tab == tab) {
    ClearLessonTapeScope();
  }
  it->second->available = false;
  InvalidateResumeForTab(tab);
  ClearHandoffForTab(tab);
  RefreshTab(tab);
  PruneTab(tab);
  NotifyUpdates();
}

void WheelController::ClearTabs() {
  ClearLessonTapeScope();
  for (auto& [lane, run] : runs_) {
    run.RetireExecution();
    run.terminal = true;
  }
  for (const auto& [tab, entry] : tabs_) {
    entry->available = false;
    RefreshTab(tab);
  }
  std::erase_if(tabs_,
                [](const auto& tab) { return tab.second->changed.empty(); });
  NotifyUpdates();
}

bool WheelController::TakeWheelOnUserInput(TabKey tab,
                                           bool lesson_click_follows) {
  auto it = tabs_.find(tab);
  const auto lane = registry_->LaneOf(tab);
  if (it == tabs_.end() || !lane) {
    return false;
  }
  auto run = runs_.find(*lane);
  if (run == runs_.end()) {
    return false;
  }
  const bool lesson_click_edge =
      lesson_click_follows && lesson_scope_ && lesson_scope_->tab == tab &&
      CanRecordLessonClick(*lesson_scope_, *lane, base::TimeTicks::Now(),
                           /*user_input_took_wheel=*/false);
  run->second.tape_private = true;
  const bool retired_original_lesson =
      !lesson_click_edge && !original_lesson_token_.is_empty() &&
      original_lesson_lane_ == *lane;
  if (retired_original_lesson) {
    ClearLessonTapeScope();
  }
  const bool resume_was_pending = run->second.resume.has_value();
  if (resume_was_pending) {
    InvalidateResume(run->second);
    SchedulePause(*lane);
  }
  if (it->second->snapshot.driver != WheelDriver::kMagican) {
    if (resume_was_pending) {
      RefreshLane(*lane);
    } else if (retired_original_lesson) {
      RefreshTab(tab);
    }
    return lesson_click_edge;
  }
  it->second->user_hold = true;
  run->second.pause_needed = true;
  auto weak = weak_factory_.GetWeakPtr();
  RefreshLane(*lane);
  if (weak) {
    SendPendingPause(*lane);
  }
  return lesson_click_edge;
}

bool WheelController::CanRequestResume(TabKey tab,
                                       std::string_view lane,
                                       std::string_view execution_id) const {
  const std::string lane_id(lane);
  const auto found = runs_.find(lane_id);
  const auto entry = tabs_.find(tab);
  return !send_control_.is_null() && found != runs_.end() &&
         entry != tabs_.end() && registry_->RunIsOpen(lane_id) &&
         registry_->IsOwned(lane_id, tab) &&
         found->second.execution_id == execution_id &&
         !found->second.terminal && !found->second.handoff &&
         !found->second.needs_user && !found->second.resume &&
         entry->second->snapshot.driver == WheelDriver::kYou &&
         (entry->second->user_hold || found->second.paused);
}

bool WheelController::RequestResume(TabKey tab,
                                    std::string_view lane,
                                    std::string_view execution_id) {
  if (!CanRequestResume(tab, lane, execution_id)) {
    return false;
  }

  const std::string lane_id(lane);
  Run& run = runs_.at(lane_id);
  // Keep a local hold even if a generic running push arrives in the meantime.
  const std::string id = base::Uuid::GenerateRandomV4().AsLowercaseString();
  const uint64_t revision = tabs_.at(tab)->snapshot.revision;
  run.resume_required = true;
  run.resume =
      ResumeRequest{tab, revision, id, base::TimeTicks::Now() + kResumeTimeout};
  run.resume_timeout.Start(FROM_HERE, kResumeTimeout,
                           base::BindOnce(&WheelController::OnResumeTimeout,
                                          weak_factory_.GetWeakPtr(), lane_id));
  auto weak = weak_factory_.GetWeakPtr();
  const bool sent = send_control_.Run(lane, execution_id,
                                      ExecutionControlAction::kResume, id);
  if (!sent && weak) {
    // The transport may synchronously remove the last connection.
    auto current = runs_.find(lane_id);
    if (current != runs_.end() && current->second.resume &&
        current->second.resume->id == id) {
      current->second.resume.reset();
      current->second.resume_timeout.Stop();
    }
  }
  if (weak) {
    RefreshLane(lane_id);
  }
  return sent;
}

bool WheelController::CanRequestPeerTakeover(
    TabKey tab,
    std::string_view lane,
    std::string_view execution_id) const {
  const std::string lane_id(lane);
  const auto found = runs_.find(lane_id);
  const auto entry = tabs_.find(tab);
  if (found == runs_.end() || entry == tabs_.end() ||
      !entry->second->available || !registry_->RunIsOpen(lane_id) ||
      !registry_->IsOwned(lane_id, tab) ||
      found->second.execution_id != execution_id || found->second.terminal ||
      entry->second->snapshot.driver != WheelDriver::kPeer ||
      !found->second.peer_grant || found->second.peer_grant->lane != lane ||
      found->second.peer_grant->tab_id != tab ||
      found->second.peer_grant->execution_id != execution_id) {
    return false;
  }
  return CanRequestPeerTakeoverForEntry(tab, found->second, *entry->second);
}

bool WheelController::CanRequestPeerTakeoverForEntry(TabKey tab,
                                                     const Run& run,
                                                     const Entry& entry) const {
  if (send_peer_grant_release_.is_null() || !run.peer_grant) {
    return false;
  }
  if (!run.peer_takeover) {
    return true;
  }
  const Run::PeerTakeover& request = *run.peer_takeover;
  return request.tab == tab && request.grant == *run.peer_grant &&
         request.document_generation == entry.document_generation &&
         request.document.IsValid() &&
         request.retry_count < kMaxPeerTakeoverRetries &&
         (request.state == PeerTakeoverState::kRefused ||
          request.state == PeerTakeoverState::kUncertain ||
          request.state == PeerTakeoverState::kDisconnected);
}

bool WheelController::RequestPeerTakeover(TabKey tab,
                                          std::string_view lane,
                                          std::string_view execution_id,
                                          content::WeakDocumentPtr document) {
  if (!document.IsValid() || !CanRequestPeerTakeover(tab, lane, execution_id)) {
    return false;
  }
  const std::string lane_id(lane);
  auto run_it = runs_.find(lane_id);
  auto entry_it = tabs_.find(tab);
  if (run_it == runs_.end() || entry_it == tabs_.end()) {
    return false;
  }
  Run& run = run_it->second;
  if (!run.peer_takeover) {
    run.peer_takeover = Run::PeerTakeover{
        .tab = tab,
        .document_generation = entry_it->second->document_generation,
        .document = std::move(document),
        .request_id = base::Uuid::GenerateRandomV4().AsLowercaseString(),
        .grant = *run.peer_grant,
        .state = PeerTakeoverState::kPending,
    };
  } else {
    ++run.peer_takeover->retry_count;
    run.peer_takeover->state = PeerTakeoverState::kPending;
  }
  const std::string request_id = run.peer_takeover->request_id;
  const automation::PeerGrant grant = run.peer_takeover->grant;
  auto weak = weak_factory_.GetWeakPtr();
  const bool sent = send_peer_grant_release_.Run(request_id, grant);
  if (!weak) {
    return sent;
  }
  auto current = runs_.find(lane_id);
  if (current == runs_.end() || !current->second.peer_takeover ||
      current->second.peer_takeover->request_id != request_id) {
    return false;
  }
  if (!sent) {
    current->second.peer_takeover->state = PeerTakeoverState::kDisconnected;
  }
  RefreshLane(lane_id);
  return sent;
}

bool WheelController::OnPeerGrantReleaseAcknowledged(
    std::string_view request_id,
    const automation::PeerGrant& grant,
    std::string_view outcome) {
  auto found = runs_.find(grant.lane);
  if (found == runs_.end() || !found->second.peer_takeover ||
      found->second.peer_takeover->request_id != request_id ||
      found->second.peer_takeover->grant != grant ||
      found->second.execution_id != grant.execution_id ||
      !registry_->RunIsOpen(grant.lane)) {
    return false;
  }
  Run& run = found->second;
  Run::PeerTakeover& request = *run.peer_takeover;
  auto entry_it = tabs_.find(request.tab);
  if (entry_it == tabs_.end() || !entry_it->second->available ||
      !registry_->IsOwned(grant.lane, request.tab) ||
      grant.tab_id != request.tab ||
      !request.document.IsValid() ||
      request.document_generation != entry_it->second->document_generation ||
      (run.peer_grant && *run.peer_grant != grant)) {
    request.state = PeerTakeoverState::kStale;
    RefreshLane(grant.lane);
    return true;
  }
  if (outcome == "uncertain") {
    request.state = PeerTakeoverState::kUncertain;
    RefreshLane(grant.lane);
    return true;
  }
  if (outcome == "refused") {
    request.state = PeerTakeoverState::kRefused;
    RefreshLane(grant.lane);
    return true;
  }
  if (outcome == "disconnected") {
    request.state = PeerTakeoverState::kDisconnected;
    RefreshLane(grant.lane);
    return true;
  }
  if (outcome == "stale") {
    request.state = PeerTakeoverState::kStale;
    RefreshLane(grant.lane);
    return true;
  }
  if (outcome != "released") {
    return false;
  }

  // The exact engine acknowledgement is the only authority to move this
  // browser tab from peer control to the local owner's hold.
  run.released_peer_grant = grant;
  run.peer_grant.reset();
  run.peer_name.clear();
  run.peer_takeover.reset();
  run.pause_needed = true;
  run.pause_sent = false;
  run.paused = true;
  auto entry = entry_it->second;
  entry->user_hold = true;
  entry->run_epoch = run.epoch;
  auto weak = weak_factory_.GetWeakPtr();
  RefreshLane(grant.lane);
  if (weak) {
    SendPendingPause(grant.lane);
  }
  return true;
}

void WheelController::OnControlConnectionChanged(bool connected) {
  if (!connected) {
    if (!original_lesson_token_.is_empty()) {
      const auto tab = lesson_scope_->tab;
      ClearLessonTapeScope();
      RefreshTab(tab);
    }
    for (auto& [lane, run] : runs_) {
      if (run.resume) {
        InvalidateResume(run);
        for (TabKey tab : registry_->OwnedTabs(lane)) {
          RefreshTab(tab);
        }
      }
      // A transport may have closed before delivering the queued pause.
      // A reconnect can retry the same UUID until it is acknowledged.
      if (run.pause_request_id) {
        run.pause_sent = false;
      }
      if (run.peer_takeover &&
          run.peer_takeover->state == PeerTakeoverState::kPending) {
        run.peer_takeover->state = PeerTakeoverState::kDisconnected;
        for (TabKey tab : registry_->OwnedTabs(lane)) {
          RefreshTab(tab);
        }
      }
    }
    NotifyUpdates();
    return;
  }
  std::vector<std::string> lanes;
  for (const auto& [lane, run] : runs_) {
    if (run.pause_needed && !run.pause_sent) {
      lanes.push_back(lane);
    }
  }
  auto weak = weak_factory_.GetWeakPtr();
  for (const auto& lane : lanes) {
    SendPendingPause(lane);
    if (!weak) {
      return;
    }
  }
}

std::optional<uint64_t> WheelController::AgentRevision(TabKey tab) const {
  auto it = tabs_.find(tab);
  if (it == tabs_.end() ||
      it->second->snapshot.driver != WheelDriver::kMagican) {
    return std::nullopt;
  }
  return it->second->snapshot.revision;
}

std::optional<uint64_t> WheelController::TapeCaptureRevision(
    TabKey tab,
    std::string_view execution_id) const {
  const auto lane = registry_->LaneOf(tab);
  const auto found = lane ? runs_.find(*lane) : runs_.end();
  if (found == runs_.end() || found->second.tape_private ||
      found->second.execution_id != execution_id) {
    return std::nullopt;
  }
  return AgentRevision(tab);
}

bool WheelController::HasUserHold(TabKey tab) const {
  auto entry = tabs_.find(tab);
  return entry != tabs_.end() && entry->second->user_hold;
}

void WheelController::SetLessonTapeScope(
    std::optional<LessonTapeScope> scope) {
  if (original_lesson_token_.is_empty()) {
    UpdateLessonTapeScope(std::move(scope));
  }
}

bool WheelController::HasOriginalLessonAuthority(
    TabKey tab,
    const std::string& lane,
    std::string_view execution_id) const {
  const auto run = runs_.find(lane);
  return registry_->RunIsOpen(lane) && registry_->BoundTab(lane) == tab &&
         registry_->IsOwned(lane, tab) &&
         registry_->OwnedTabs(lane).size() == 1 && run != runs_.end() &&
         !run->second.terminal && run->second.execution_id == execution_id &&
         TapeCaptureRevision(tab, execution_id).has_value();
}

std::optional<std::string> WheelController::ReadOriginalLessonExecution(
    TabKey tab,
    const std::string& lane) const {
  const auto run = runs_.find(lane);
  if (lesson_scope_ || run == runs_.end() || run->second.terminal ||
      run->second.execution_id.empty() ||
      !HasOriginalLessonAuthority(tab, lane, run->second.execution_id)) {
    return std::nullopt;
  }
  return run->second.execution_id;
}

base::ScopedClosureRunner WheelController::BindOriginalLessonExecution(
    LessonTapeScope scope,
    const std::string& lane) {
  const TabKey tab = scope.tab;
  const std::string execution_id = scope.execution_id;
  const auto current = [&] {
    return HasOriginalLessonAuthority(tab, lane, execution_id);
  };
  if (lesson_scope_ || scope.lesson_id.empty() || scope.tab_revision.empty() ||
      !current()) {
    return {};
  }
  const auto token = base::UnguessableToken::Create();
  const auto weak = weak_factory_.GetWeakPtr();
  const auto finish = [&] {
    return base::BindOnce(&WheelController::EndOriginalLessonExecution, weak,
                          token);
  };
  original_lesson_token_ = token;
  original_lesson_lane_ = lane;
  scope.lease_deadline = base::TimeTicks::Now() + kOriginalLessonTimeout;
  original_lesson_timeout_.Start(FROM_HERE, kOriginalLessonTimeout, finish());
  UpdateLessonTapeScope(std::move(scope));
  if (!weak || original_lesson_token_ != token || !current()) {
    finish().Run();
    return {};
  }
  return base::ScopedClosureRunner(finish());
}

void WheelController::EndOriginalLessonExecution(base::UnguessableToken token) {
  if (original_lesson_token_ != token) {
    return;
  }
  const auto tab = lesson_scope_->tab;
  ClearLessonTapeScope();
  RefreshTab(tab);
  NotifyUpdates();
}

void WheelController::ClearLessonTapeScope() {
  lesson_scope_.reset();
  original_lesson_token_ = {};
  original_lesson_lane_.clear();
  original_lesson_timeout_.Stop();
  last_lesson_click_at_ = base::TimeTicks();
}

void WheelController::UpdateLessonTapeScope(
    std::optional<LessonTapeScope> scope) {
  if (scope) {
    const auto it = tabs_.find(scope->tab);
    if (scope->tab == 0 || it == tabs_.end()) {
      scope.reset();
    } else {
      scope->document_generation = it->second->document_generation;
    }
  }
  if (scope == lesson_scope_) {
    return;
  }
  const auto previous = lesson_scope_;
  lesson_scope_ = std::move(scope);
  last_lesson_click_at_ = base::TimeTicks();
  if (previous) {
    RefreshTab(previous->tab);
  }
  if (lesson_scope_) {
    RefreshTab(lesson_scope_->tab);
  }
  NotifyUpdates();
}

std::optional<std::string> WheelController::LaneForExecution(
    std::string_view execution_id) const {
  for (const auto& [lane, run] : runs_) {
    if (run.execution_id == execution_id) {
      return lane;
    }
  }
  return std::nullopt;
}

void WheelController::SetLessonClickCallback(LessonClickCallback callback) {
  lesson_click_callback_ = std::move(callback);
}

void WheelController::NotifyLessonUserClick(TabKey tab,
                                            base::TimeTicks now,
                                            bool user_input_took_wheel) {
  if (!lesson_scope_ || lesson_scope_->tab != tab ||
      lesson_click_callback_.is_null()) {
    return;
  }
  const auto it = tabs_.find(tab);
  if (it == tabs_.end() ||
      it->second->document_generation != lesson_scope_->document_generation) {
    return;
  }
  const auto lane = registry_->LaneOf(tab);
  if (!lane || !registry_->RunIsOpen(*lane) ||
      !registry_->IsOwned(*lane, tab) ||
      (!original_lesson_token_.is_empty() &&
       (*lane != original_lesson_lane_ || registry_->BoundTab(*lane) != tab ||
        registry_->OwnedTabs(*lane).size() != 1))) {
    return;
  }
  const auto run = runs_.find(*lane);
  if (run == runs_.end() || run->second.terminal ||
      run->second.execution_id != lesson_scope_->execution_id ||
      !CanRecordLessonClick(*lesson_scope_, *lane, now,
                            user_input_took_wheel) ||
      (last_lesson_click_at_ != base::TimeTicks() &&
       now - last_lesson_click_at_ < kLessonClickInterval)) {
    return;
  }
  last_lesson_click_at_ = now;
  const std::string request_id =
      base::Uuid::GenerateRandomV4().AsLowercaseString();
  const auto token = original_lesson_token_;
  auto weak = weak_factory_.GetWeakPtr();
  lesson_click_callback_.Run(*lesson_scope_, *lane, request_id,
                             user_input_took_wheel);
  if (weak && user_input_took_wheel && !token.is_empty() &&
      weak->original_lesson_token_ == token && weak->lesson_scope_ &&
      weak->lesson_scope_->tab == tab) {
    weak->ClearLessonTapeScope();
    weak->RefreshTab(tab);
    weak->NotifyUpdates();
  }
}

bool WheelController::CanRecordLessonClick(const LessonTapeScope& scope,
                                            std::string_view lane,
                                            base::TimeTicks now,
                                            bool user_input_took_wheel) const {
  if (!lesson_scope_ || *lesson_scope_ != scope || lane.empty()) {
    return false;
  }
  const auto run = runs_.find(std::string(lane));
  if (run == runs_.end() || run->second.terminal ||
      run->second.execution_id != scope.execution_id) {
    return false;
  }
  if (original_lesson_token_.is_empty()) {
    return true;
  }
  return original_lesson_lane_ == lane && !scope.lease_deadline.is_null() &&
         now < scope.lease_deadline &&
         (user_input_took_wheel || !run->second.tape_private) &&
         registry_->RunIsOpen(lane) && registry_->IsOwned(lane, scope.tab) &&
         registry_->BoundTab(lane) == scope.tab &&
         registry_->OwnedTabs(lane).size() == 1;
}

bool WheelController::IsSignInHandoffTab(TabKey tab) const {
  const auto lane = registry_->LaneOf(tab);
  const auto run = lane ? runs_.find(*lane) : runs_.end();
  return run != runs_.end() && run->second.handoff_tab == tab;
}

base::CallbackListSubscription WheelController::WatchWheel(
    TabKey tab,
    WheelChanged callback) {
  auto entry = GetOrCreateEntry(tab);
  const WheelSnapshot initial = entry->snapshot;
  // A subscriber added by a notification may already have seen a snapshot
  // newer than ones still in the delivery queue.
  auto subscription = entry->changed.Add(base::BindRepeating(
      [](uint64_t initial_revision, const WheelChanged& callback,
         WheelSnapshot update) {
        if (update.revision > initial_revision) {
          callback.Run(update);
        }
      },
      initial.revision, callback));
  callback.Run(initial);
  return subscription;
}

bool WheelController::AcceptsStatus(
    const automation::LaneStatus& status) const {
  auto found = runs_.find(status.lane);
  if (found == runs_.end()) {
    return !status.control_request_id;
  }
  const Run& run = found->second;
  if (run.retired_executions.contains(status.execution_id) ||
      (run.terminal && run.execution_id == status.execution_id)) {
    return false;
  }
  if (!status.control_request_id) {
    return true;
  }
  if (run.execution_id != status.execution_id) {
    return false;
  }
  switch (status.status) {
    case LaneRunStatus::kRunning:
    case LaneRunStatus::kWaitingChildren:
      return (run.resume && run.resume->id == *status.control_request_id) ||
             run.abandoned_resumes.contains(*status.control_request_id);
    case LaneRunStatus::kPaused:
      return run.pause_request_id == status.control_request_id;
    default:
      return false;
  }
}

void WheelController::OnLaneStatusChanged(
    const automation::LaneStatus& status) {
  if (!registry_->RunIsOpen(status.lane) || !AcceptsStatus(status)) {
    return;
  }
  Run& run = runs_[status.lane];
  const bool learning_execution = !run.execution_id;
  if (run.execution_id != status.execution_id) {
    if (!learning_execution) {
      run.RetireExecution();
      run.epoch = ++run_epoch_;
    }
    run.execution_id = status.execution_id;
  }
  if (status.control_request_id) {
    if (IsActiveExecution(status.status)) {
      if (IsCurrentResume(status.lane, run, *status.control_request_id)) {
        ReleaseHold(status.lane, run);
      } else if (run.resume && run.resume->id == *status.control_request_id) {
        InvalidateResume(run);
        run.abandoned_resumes.erase(*status.control_request_id);
      } else {
        run.abandoned_resumes.erase(*status.control_request_id);
        // An earlier recovery pause can race the abandoned Resume and
        // arrive while the daemon still sees a paused run. Re-arm once on
        // this later evidence that it resumed, even without a pause echo.
        if (run.pause_sent && !run.resume) {
          run.RearmPause();
        }
      }
    } else {
      run.pause_request_id.reset();
    }
  }

  // An active status without an echo can arrive after an invalidation.
  // Retry an early pause at most once on that evidence.
  if (IsActiveExecution(status.status) && !status.control_request_id &&
      !run.resume && !run.abandoned_resumes.empty() &&
      !run.repaused_on_running_hint) {
    run.repaused_on_running_hint = true;
    if (run.pause_sent) {
      run.RearmPause();
    }
  }

  const bool external_wait = status.status == LaneRunStatus::kWaitingUser &&
                             status.input_type == "external_action";
  if (status.status == LaneRunStatus::kPaused || external_wait) {
    run.paused = true;
  } else if (!run.pause_needed && !run.resume_required) {
    run.paused = false;
  }
  run.terminal = status.status == LaneRunStatus::kSucceeded ||
                 status.status == LaneRunStatus::kFailed;
  if (run.terminal && original_lesson_lane_ == status.lane &&
      !original_lesson_token_.is_empty()) {
    ClearLessonTapeScope();
  }
  if (status.peer_grant && run.released_peer_grant &&
      *status.peer_grant != *run.released_peer_grant) {
    run.released_peer_grant.reset();
  }
  if (status.peer_grant && run.released_peer_grant &&
      *status.peer_grant == *run.released_peer_grant) {
    run.peer_grant.reset();
    run.peer_name.clear();
  } else {
    run.peer_grant = status.peer_grant;
    run.peer_name = status.peer.value_or(std::string());
  }
  if (run.peer_takeover && status.peer_grant &&
      *status.peer_grant != run.peer_takeover->grant) {
    // A different opaque generation cannot be affected by the old request.
    // Retire that request and expose the newly projected grant independently.
    run.peer_takeover.reset();
  }
  run.handoff = status.status == LaneRunStatus::kWaitingUser &&
                status.input_type == "browser_handoff";
  run.needs_user = ((status.status == LaneRunStatus::kPaused ||
                     status.status == LaneRunStatus::kWaitingUser) &&
                    status.escalation && !status.escalation->empty()) ||
                   (status.status == LaneRunStatus::kWaitingUser &&
                    !external_wait && !run.handoff);
  const bool became_tape_private =
      !run.tape_private && (run.handoff || run.needs_user);
  run.tape_private |= run.handoff || run.needs_user;
  if (became_tape_private && original_lesson_lane_ == status.lane &&
      !original_lesson_token_.is_empty()) {
    ClearLessonTapeScope();
  }
  if ((run.handoff || run.needs_user) && run.resume) {
    InvalidateResume(run);
  }
  run.handoff_tab.reset();
  if (run.handoff) {
    if (status.handoff_target_id && !find_handoff_tab_.is_null()) {
      const auto target = find_handoff_tab_.Run(*status.handoff_target_id);
      if (target && registry_->IsOwned(status.lane, *target) &&
          tabs_.contains(*target) && tabs_.at(*target)->available) {
        run.handoff_tab = *target;
      }
    }
  }
  // The first status binds an identity to the same browser-local run. It
  // fences older reservations, while preserving a hold taken before status.
  auto weak = weak_factory_.GetWeakPtr();
  RefreshLane(status.lane, /*invalidate_revision=*/learning_execution);
  if (weak) {
    SendPendingPause(status.lane);
  }
}

void WheelController::OnLaneRevoked(const std::string& lane) {
  OnLaneRunEnded(lane);
}

void WheelController::OnLaneRunOpened(const std::string& lane) {
  if (original_lesson_lane_ == lane && !original_lesson_token_.is_empty()) {
    ClearLessonTapeScope();
  }
  Run& run = runs_[lane];
  run.RetireExecution();
  // Regrant opens a new browser run. The daemon may reuse its execution ID.
  run.retired_executions.clear();
  run.epoch = ++run_epoch_;
  RefreshLane(lane);
}

void WheelController::OnLaneRunEnded(const std::string& lane) {
  if (auto it = runs_.find(lane); it != runs_.end()) {
    it->second.RetireExecution();
  }
  if (lesson_scope_ && (original_lesson_lane_ == lane ||
                        registry_->LaneOf(lesson_scope_->tab) == lane)) {
    ClearLessonTapeScope();
  }
  RefreshLane(lane);
}

void WheelController::OnTabControlChanged(TabKey tab) {
  if (registry_->GetControl(tab) == Control::kUser) {
    if (const auto lane = registry_->LaneOf(tab); lane) {
      runs_[*lane].tape_private = true;
    }
  }
  InvalidateResumeForTab(tab);
  RefreshTab(tab, /*invalidate_revision=*/true);
  NotifyUpdates();
}

void WheelController::OnTabLaneChanged(TabKey tab,
                                       const std::optional<std::string>& lane) {
  if (!original_lesson_token_.is_empty() &&
      ((lesson_scope_->tab == tab && lane != original_lesson_lane_) ||
       (lesson_scope_->tab != tab && lane == original_lesson_lane_))) {
    const auto lesson_tab = lesson_scope_->tab;
    ClearLessonTapeScope();
    RefreshTab(lesson_tab);
  }
  if (!lane) {
    InvalidateResumeForTab(tab);
    ClearHandoffForTab(tab);
  }
  RefreshTab(tab);
  NotifyUpdates();
}

scoped_refptr<WheelController::Entry> WheelController::GetOrCreateEntry(
    TabKey tab) {
  auto [it, inserted] = tabs_.try_emplace(tab);
  if (inserted) {
    auto entry = base::MakeRefCounted<Entry>();
    entry->changed.set_removal_callback(base::BindRepeating(
        &WheelController::PruneTab, weak_factory_.GetWeakPtr(), tab));
    it->second = std::move(entry);
  }
  return it->second;
}

void WheelController::PruneTab(TabKey tab) {
  auto it = tabs_.find(tab);
  if (it != tabs_.end() && !it->second->available &&
      it->second->changed.empty()) {
    tabs_.erase(it);
  }
}

void WheelController::SendPendingPause(const std::string& lane) {
  auto found = runs_.find(lane);
  if (send_control_.is_null() || found == runs_.end() ||
      !registry_->RunIsOpen(lane) || !found->second.execution_id ||
      !found->second.pause_needed || found->second.pause_sent ||
      found->second.terminal || found->second.handoff ||
      found->second.needs_user) {
    return;
  }
  Run& run = found->second;
  if (run.resume && IsCurrentResume(lane, run, run.resume->id)) {
    return;
  }
  const auto owned = registry_->OwnedTabs(lane);
  if (owned.empty() || (!run.resume_required &&
                        std::ranges::none_of(owned, [this, &run](TabKey tab) {
                          auto entry = tabs_.find(tab);
                          return entry != tabs_.end() &&
                                 entry->second->available &&
                                 entry->second->run_epoch == run.epoch &&
                                 entry->second->user_hold;
                        }))) {
    run.pause_needed = false;
    run.pause_request_id.reset();
    return;
  }
  if (!run.pause_request_id) {
    run.pause_request_id = base::Uuid::GenerateRandomV4().AsLowercaseString();
  }
  const std::string id = *run.pause_request_id;
  const std::string execution = *run.execution_id;
  // Mark before queuing so a reconnect or another gesture can't duplicate it.
  run.pause_sent = true;
  auto weak = weak_factory_.GetWeakPtr();
  if (!send_control_.Run(lane, execution, ExecutionControlAction::kPause, id) &&
      weak) {
    auto current = runs_.find(lane);
    if (current != runs_.end() && current->second.pause_request_id == id) {
      current->second.pause_sent = false;
    }
  }
}

void WheelController::InvalidateResumeForTab(TabKey tab) {
  for (auto& [lane, run] : runs_) {
    if (run.resume && run.resume->tab == tab) {
      InvalidateResume(run);
      SchedulePause(lane);
      for (TabKey other : registry_->OwnedTabs(lane)) {
        if (other != tab) {
          RefreshTab(other);
        }
      }
      return;
    }
  }
}

void WheelController::InvalidateResume(Run& run) {
  run.abandoned_resumes.insert(std::move(run.resume->id));
  run.repaused_on_running_hint = false;
  run.resume.reset();
  run.resume_timeout.Stop();
  // The old pause cannot protect against a Resume already queued on the
  // authenticated link. Retry with a fresh ID so the daemon applies it again.
  run.RearmPause();
}

void WheelController::OnResumeTimeout(const std::string& lane) {
  auto found = runs_.find(lane);
  if (found != runs_.end() && found->second.resume) {
    InvalidateResume(found->second);
    auto weak = weak_factory_.GetWeakPtr();
    RefreshLane(lane);
    if (weak) {
      SendPendingPause(lane);
    }
  }
}

void WheelController::SchedulePause(const std::string& lane) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&WheelController::SendPendingPause,
                                weak_factory_.GetWeakPtr(), lane));
}

bool WheelController::IsCurrentResume(const std::string& lane,
                                      const Run& run,
                                      std::string_view id) const {
  if (!run.resume || run.resume->id != id ||
      base::TimeTicks::Now() >= run.resume->deadline) {
    return false;
  }
  auto entry = tabs_.find(run.resume->tab);
  return entry != tabs_.end() && registry_->IsOwned(lane, run.resume->tab) &&
         entry->second->snapshot.revision == run.resume->revision;
}

void WheelController::ReleaseHold(const std::string& lane, Run& run) {
  run.resume.reset();
  run.resume_timeout.Stop();
  run.abandoned_resumes.clear();
  run.repaused_on_running_hint = false;
  run.resume_required = false;
  run.paused = false;
  run.pause_needed = false;
  run.pause_sent = false;
  run.pause_request_id.reset();
  for (TabKey tab : registry_->OwnedTabs(lane)) {
    auto held = tabs_.find(tab);
    if (held != tabs_.end()) {
      held->second->user_hold = false;
    }
  }
}

void WheelController::ClearHandoffForTab(TabKey tab) {
  for (auto& [lane, run] : runs_) {
    if (run.handoff_tab == tab) {
      run.handoff_tab.reset();
      for (TabKey owned : registry_->OwnedTabs(lane)) {
        RefreshTab(owned);
      }
      return;
    }
  }
}

void WheelController::RefreshLane(const std::string& lane,
                                  bool invalidate_revision) {
  for (TabKey tab : registry_->OwnedTabs(lane)) {
    RefreshTab(tab, invalidate_revision);
  }
  NotifyUpdates();
}

void WheelController::RefreshTab(TabKey tab, bool invalidate_revision) {
  auto it = tabs_.find(tab);
  if (it == tabs_.end()) {
    return;
  }
  const auto& entry = it->second;
  uint64_t epoch = 0;
  std::optional<WheelDriver> driver;
  bool resume_pending = false;
  bool peer_release_available = false;
  PeerTakeoverState peer_takeover_state = PeerTakeoverState::kNone;
  bool tutor = false;
  std::string peer_name;
  if (entry->available) {
    const std::optional<std::string> lane = registry_->LaneOf(tab);
    if (lane && registry_->RunIsOpen(*lane)) {
      auto run = runs_.find(*lane);
      if (run != runs_.end()) {
        epoch = run->second.epoch;
      }
      if (run != runs_.end() && !run->second.terminal) {
        const Run& state = run->second;
        resume_pending = state.resume.has_value();
        const bool holds_this_run =
            entry->user_hold && entry->run_epoch == epoch;
        const auto matches_tab = [&](const automation::PeerGrant& grant) {
          return grant.tab_id == tab && grant.lane == *lane &&
                 state.execution_id == grant.execution_id;
        };
        const bool current_peer =
            state.peer_grant && matches_tab(*state.peer_grant);
        const bool released_peer =
            holds_this_run && state.handoff && state.released_peer_grant &&
            (!state.handoff_tab || state.handoff_tab == tab) &&
            matches_tab(*state.released_peer_grant);
        if (current_peer) {
          // During a sign-in handoff, this exact peer owns the original tab.
          // Attention still owns the pending sign-in request.
          driver = WheelDriver::kPeer;
          peer_name = state.peer_name;
          if (state.peer_takeover && state.peer_takeover->tab == tab) {
            peer_takeover_state = state.peer_takeover->state;
          }
          peer_release_available =
              CanRequestPeerTakeoverForEntry(tab, state, *entry);
        } else if (released_peer) {
          driver = WheelDriver::kYou;
        } else if (state.needs_user || state.handoff_tab == tab) {
          driver = WheelDriver::kNeedsYou;
        } else if (registry_->GetControl(tab) == Control::kUser ||
                   holds_this_run || state.paused ||
                   (state.handoff && !state.handoff_tab)) {
          driver = WheelDriver::kYou;
        } else if (!state.peer_grant && !state.peer_name.empty()) {
          // A legacy peer label has no exact takeover authority.
          driver = WheelDriver::kPeer;
          peer_name = state.peer_name;
        } else {
          driver = WheelDriver::kMagican;
          tutor =
              lesson_scope_ && lesson_scope_->tab == tab &&
              lesson_scope_->execution_id == state.execution_id &&
              lesson_scope_->document_generation == entry->document_generation;
        }
      }
    }
  }

  const bool revision_changed = entry->snapshot.driver != driver ||
                                entry->snapshot.peer_name != peer_name ||
                                entry->snapshot.peer_release_available !=
                                    peer_release_available ||
                                entry->snapshot.peer_takeover_state !=
                                    peer_takeover_state ||
                                entry->snapshot.tutor != tutor ||
                                entry->run_epoch != epoch ||
                                (driver && invalidate_revision);
  if (!revision_changed && entry->snapshot.resume_pending == resume_pending) {
    return;
  }
  if (entry->run_epoch != epoch) {
    entry->user_hold = false;
  }
  entry->run_epoch = epoch;
  entry->snapshot = {
      .driver = driver,
      .revision = revision_changed ? ++revision_ : entry->snapshot.revision,
      .resume_pending = resume_pending,
      .tutor = tutor,
      .peer_name = peer_name,
      .peer_release_available = peer_release_available,
      .peer_takeover_state = peer_takeover_state,
  };
  if (!entry->changed.empty()) {
    updates_.push_back({entry, entry->snapshot});
  }
}

void WheelController::NotifyUpdates() {
  if (notifying_ || updates_.empty()) {
    return;
  }
  notifying_ = true;
  auto weak = weak_factory_.GetWeakPtr();
  while (!updates_.empty()) {
    auto update = std::move(updates_.front());
    updates_.pop_front();
    // Retain the callback list until dispatch unwinds, including if a
    // callback closes the tab, unsubscribes or triggers another update.
    update.entry->changed.Notify(update.snapshot);
    if (!weak) {
      return;
    }
  }
  notifying_ = false;
}

}  // namespace magican::wheel
