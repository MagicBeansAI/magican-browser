// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/decision_preview.h"

namespace magican::live_automation {
namespace {

DecisionPreview::Choice Project(const DecisionRequest& request) {
  return {request.request_id, request.revision, request.binding_id,
          request.step};
}

}  // namespace

DecisionPreview::DecisionPreview(Scope scope,
                                 uint64_t report_id,
                                 TimePoint deadline)
    : scope_(scope), deadline_(deadline), session_(scope.owner, report_id) {
  if (!scope.connection || !scope.instruction_revision ||
      !scope.policy_revision || !scope.tab || !scope.primary_frame ||
      !scope.document_epoch || !scope.route_revision) {
    Stop();
  }
}

void DecisionPreview::OnChange(Scope current, TimePoint now, Change change) {
  if (Active(current, now) && change != Change::kUnrelated) {
    // Even an identical-looking refresh must reacquire the binding.
    session_.Invalidate();
  }
}

std::optional<DecisionPreview::Capture> DecisionPreview::TakeRead(
    Scope current,
    TimePoint now) {
  if (!Active(current, now)) {
    return std::nullopt;
  }
  const auto token = session_.TakeRead();
  if (!token.sequence) {
    return std::nullopt;
  }
  return Capture{scope_, token};
}

void DecisionPreview::OnObservation(Scope current,
                                    TimePoint now,
                                    Capture capture,
                                    const Observation& view) {
  if (Active(current, now) && capture.scope == scope_) {
    session_.OnObservation(capture.read, view);
  }
}

void DecisionPreview::OnTimer(Scope current, TimePoint now) {
  Active(current, now);
}

std::optional<uint64_t> DecisionPreview::Cancellation(Scope current,
                                                      TimePoint now) {
  Active(current, now);
  if (pending_ && pending_ != session_.coordinator().decision()) {
    return pending_->request_id;
  }
  return std::nullopt;
}

void DecisionPreview::Stop() {
  pending_.reset();
  session_.Stop();
}

bool DecisionPreview::Active(Scope current, TimePoint now) {
  if (current != scope_ || now >= deadline_) {
    Stop();
    return false;
  }
  const auto state = session_.coordinator().state();
  return state == Coordinator::State::kObserving ||
         state == Coordinator::State::kSelecting;
}

std::optional<DecisionPreview::Choice> DecisionPreview::Select(Scope current,
                                                              TimePoint now) {
  if (!Active(current, now) || pending_) {
    return std::nullopt;
  }
  const auto request = session_.coordinator().decision();
  if (!request || request->request_id <= last_request_) {
    return std::nullopt;
  }
  pending_ = request;
  last_request_ = request->request_id;
  return Project(*request);
}

DecisionPreview::Result DecisionPreview::OnReply(
    Scope current,
    Scope sender,
    uint64_t request_id,
    std::optional<Choice> choice,
    TimePoint now) {
  const bool active = Active(current, now);
  if (sender != scope_ || !pending_ || pending_->request_id != request_id) {
    return Result::kIgnored;
  }
  const auto request = *pending_;
  pending_.reset();
  if (!active || session_.coordinator().decision() != request) {
    return Result::kStale;
  }
  if (choice != Project(request)) {
    Stop();
    return Result::kDeclined;
  }
  return Result::kMatched;
}

}  // namespace magican::live_automation
