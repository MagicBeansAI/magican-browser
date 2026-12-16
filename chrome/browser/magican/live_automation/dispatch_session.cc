// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/dispatch_session.h"

#include <algorithm>
#include <utility>

namespace magican::live_automation {

DispatchSession::DispatchSession(InputGate::Owner owner,
                                 uint64_t report_id,
                                 std::optional<Grant> grant)
    : owner_(owner),
      report_id_(report_id),
      grant_(std::move(grant)),
      coordinator_(owner.attempt_id, report_id),
      gate_(owner) {
  if (!owner.owner_epoch) {
    Stop();
  }
}

std::optional<Settlement> DispatchSession::settlement() const {
  return unused_ ? unused_ : coordinator_.settlement();
}

void DispatchSession::Synchronize() {
  if (gate_.stopped()) {
    coordinator_.Stop();
  }
  if (requested_ && requested_ != coordinator_.decision()) {
    gate_.Invalidate();
    requested_.reset();
  }
}

ReadToken DispatchSession::TakeRead() {
  if (!dirty_ || capture_) {
    return {};
  }
  dirty_ = false;
  const auto token = coordinator_.BeginRead();
  Synchronize();
  if (token.sequence) {
    capture_ = token;
  }
  return token;
}

void DispatchSession::OnObservation(ReadToken token, const Observation& view) {
  if (capture_ != token) {
    return;
  }
  capture_.reset();
  coordinator_.OnObservation(token, view);
  Synchronize();
}

void DispatchSession::Invalidate() {
  dirty_ = true;
  coordinator_.Invalidate();
  Synchronize();
}

void DispatchSession::Stop() {
  gate_.Stop();
  coordinator_.Stop();
  requested_.reset();
}

void DispatchSession::OnTimeout() {
  gate_.Stop();
  coordinator_.OnTimeout();
  requested_.reset();
}

bool DispatchSession::BeginRequest(const InputGate::Request& request,
                                   InputGate::TimePoint deadline) {
  const auto decision = coordinator_.decision();
  if (!grant_ || !decision || request.request_id != decision->request_id ||
      request.policy_revision != grant_->policy_revision ||
      request.call.target.tab_id != grant_->tab_id ||
      request.dependency_revision != decision->revision ||
      request.call.target.handle != decision->binding_id) {
    return false;
  }
  const bool edit = decision->step == Step::kEdit;
  const auto kind = edit ? InputGate::Kind::kEdit : InputGate::Kind::kActivate;
  if (request.call.kind != kind ||
      request.call.argument !=
          (edit ? grant_->query : grant_->report_argument) ||
      request.call.expected_effect !=
          (edit ? decision->query_generation + 1 : report_id_) ||
      !gate_.BeginRequest(request, std::min(deadline, grant_->deadline))) {
    return false;
  }
  requested_ = decision;
  return true;
}

bool DispatchSession::ConfirmNeverIssued(InputGate::Owner owner,
                                         uint64_t request_id) {
  if (!gate_.ConfirmNeverIssued(owner, request_id)) {
    return false;
  }
  if (requested_) {
    Stop();  // Current request declined. No retry on the same evidence.
  }
  return true;
}

InputGate::Result DispatchSession::Dispatch(const InputGate::Permit& permit,
                                           const InputGate::Request& current,
                                           InputGate::TimePoint now) {
  using Result = InputGate::Result;
  const bool reserve = gate_.CanReserve(permit);
  bool armed = false;
  if (reserve) {
    armed = requested_ &&
            coordinator_.BeginDispatch(*requested_, permit.operation_id);
    requested_.reset();
    if (!armed) {
      gate_.Invalidate();
    }
  }
  const auto result = gate_.TryConsume(permit, current, now);
  if (result == Result::kAdmitted) {
    RequestRefresh();
  } else if (result == Result::kRefusedBeforeInput) {
    if (armed) {
      coordinator_.OnReceipt(owner_.attempt_id, permit.operation_id,
                             Delivery::kRefusedBeforeInput);
    } else {
      unused_ = Settlement{permit.operation_id, Delivery::kRefusedBeforeInput,
                           false};
    }
  }
  Synchronize();
  return result;
}

void DispatchSession::OnReceipt(InputGate::Owner owner,
                                uint64_t operation,
                                Delivery delivery) {
  if (owner == owner_) {
    if (unused_ && operation == unused_->operation_id) {
      if (delivery != unused_->delivery) {
        unused_ = Settlement{operation, Delivery::kUnknown, false};
        Stop();
      }
      return;
    }
    const auto prior = coordinator_.state();
    coordinator_.OnReceipt(owner.attempt_id, operation, delivery);
    if (prior == Coordinator::State::kDispatching &&
        coordinator_.state() == Coordinator::State::kVerifying) {
      RequestRefresh();
    }
    Synchronize();
  }
}

void DispatchSession::OnSettlement(InputGate::Owner owner,
                                   Settlement outcome,
                                   bool persisted) {
  if (owner != owner_ || settlement() != outcome) {
    return;
  }
  if (!persisted) {
    OnTimeout();
    return;
  }
  if (!gate_.AcknowledgeSettlement(owner, outcome.operation_id)) {
    return;
  }
  if (unused_) {
    unused_.reset();
  } else {
    coordinator_.OnSettlement(owner.attempt_id, outcome, true);
  }
  Synchronize();
}

}  // namespace magican::live_automation
