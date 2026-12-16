// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/input_gate.h"

namespace magican::live_automation {
namespace {

bool HasCompleteBinding(const InputGate::Request& request) {
  const auto& call = request.call;
  const auto& target = call.target;
  return request.owner.attempt_id && request.owner.owner_epoch &&
         request.request_id && request.dependency_revision &&
         request.policy_revision && target.handle && target.tab_id &&
         target.document_epoch && target.node_id && target.facts_revision &&
         (call.kind == InputGate::Kind::kEdit ||
          call.kind == InputGate::Kind::kActivate) &&
         !call.argument.empty() && call.expected_effect;
}

}  // namespace

InputGate::InputGate(Owner owner) : owner_(owner) {}
InputGate::~InputGate() = default;

bool InputGate::BeginRequest(const Request& request, TimePoint deadline) {
  if (stopped_ || phase_ != Phase::kIdle || request.owner != owner_ ||
      request.request_id <= last_request_id_ || !HasCompleteBinding(request) ||
      (tab_id_ && request.call.target.tab_id != tab_id_)) {
    return false;
  }

  tab_id_ = request.call.target.tab_id;
  last_request_id_ = request.request_id;
  request_ = request;
  deadline_ = deadline;
  phase_ = Phase::kSelecting;
  return true;
}

bool InputGate::CanReserve(const Permit& permit) const {
  return (phase_ == Phase::kSelecting || phase_ == Phase::kInvalidated) &&
         permit.request.owner == owner_ &&
         permit.request.request_id == last_request_id_ &&
         permit.operation_id && permit.operation_id - 1 == last_operation_id_;
}

InputGate::Result InputGate::TryConsume(const Permit& permit,
                                        const Request& current,
                                        TimePoint now) {
  // Current is a trusted local reading, independent of reply provenance.
  if (current.owner != owner_ ||
      (tab_id_ && current.call.target.tab_id != tab_id_)) {
    Stop();
  }
  if (permit.request.owner != owner_ ||
      permit.request.request_id != last_request_id_ || !permit.operation_id) {
    return Result::kRejected;
  }
  if (phase_ == Phase::kUnsettled &&
      permit.operation_id == last_operation_id_) {
    return Result::kPending;
  }
  if (!CanReserve(permit)) {
    return Result::kRejected;
  }

  // A matching issuance occupies this number even on local refusal. Only a
  // trusted local observation can retire ownership, never a stale reply.
  last_operation_id_ = permit.operation_id;
  const bool admitted = phase_ == Phase::kSelecting && now < deadline_ &&
                        now < permit.expires_at &&
                        permit.request == *request_ && current == *request_;
  request_.reset();
  phase_ = Phase::kUnsettled;
  return admitted ? Result::kAdmitted : Result::kRefusedBeforeInput;
}

void InputGate::Invalidate() {
  if (phase_ == Phase::kSelecting) {
    request_.reset();
    phase_ = Phase::kInvalidated;
  }
}

bool InputGate::ConfirmNeverIssued(Owner owner, uint64_t request_id) {
  if (owner != owner_ || request_id != last_request_id_ ||
      (phase_ != Phase::kSelecting && phase_ != Phase::kInvalidated)) {
    return false;
  }
  request_.reset();
  phase_ = Phase::kIdle;
  return true;
}

bool InputGate::AcknowledgeSettlement(Owner owner, uint64_t operation_id) {
  if (owner != owner_ || phase_ != Phase::kUnsettled ||
      operation_id != last_operation_id_) {
    return false;
  }
  phase_ = Phase::kIdle;
  return true;
}

void InputGate::Stop() {
  stopped_ = true;
  Invalidate();
}

}  // namespace magican::live_automation
