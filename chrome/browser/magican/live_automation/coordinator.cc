// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/coordinator.h"

#include <cstddef>
#include <limits>

namespace magican::live_automation {
namespace {

// Bound both the work and coverage of the synthetic full read. Never choose
// from a prefix, or from a group with an unidentified or duplicate match.
uint64_t UniqueBinding(const Observation& view, uint64_t report_id) {
  constexpr std::size_t kMaxRows = 64;
  if (view.query_matches != true || !view.results_complete ||
      view.rows.size() > kMaxRows) {
    return 0;
  }
  uint64_t binding = 0;
  for (const auto& row : view.rows) {
    if (!row.report_id) {
      return 0;
    }
    if (row.report_id == report_id) {
      if (binding || !row.binding_id) {
        return 0;
      }
      binding = row.binding_id;
    }
  }
  // A private control must identify exactly one report.
  for (const auto& row : view.rows) {
    if (row.report_id != report_id && row.binding_id == binding) {
      return 0;
    }
  }
  return binding;
}

}  // namespace

Coordinator::Coordinator(uint64_t attempt_id, uint64_t report_id)
    : attempt_id_(attempt_id), report_id_(report_id) {
  if (!attempt_id || !report_id) {
    Stop();
  }
}

bool Coordinator::IsTerminal() const {
  return state_ == State::kSucceeded || state_ == State::kAlreadySatisfied ||
         state_ == State::kStopped || state_ == State::kUnresolved;
}

ReadToken Coordinator::BeginRead() {
  if (sequence_ == std::numeric_limits<uint64_t>::max()) {
    OnTimeout();
  }
  if (IsTerminal()) {
    return {};
  }
  pending_read_ = ReadToken{attempt_id_, ++sequence_};
  return *pending_read_;
}

void Coordinator::Invalidate() {
  pending_read_.reset();
  prepared_.reset();
  effect_verified_ = false;
  if (state_ == State::kSelecting) {
    state_ = State::kObserving;
  }
}

void Coordinator::OnObservation(ReadToken read, const Observation& view) {
  if (IsTerminal() || read != pending_read_ ||
      (view.correlated_operation_id &&
       view.correlated_operation_id != operation_id_)) {
    return;
  }
  pending_read_.reset();
  if (view.revision && view.revision < revision_) {
    return;
  }
  if (view.revision == revision_ && (prepared_ || effect_verified_)) {
    // Ordering proof may arrive independently of a material page change.
    // Fail closed if coverage or the binding contradicts the revision.
    const bool same = prepared_
        ? !view.destination_report_id && !view.authorized_destination &&
              view.query_generation == prepared_->query_generation &&
              (prepared_->step == Step::kEdit
                   ? view.query_matches == false &&
                         view.field_binding_id == prepared_->binding_id
                   : UniqueBinding(view, report_id_) == prepared_->binding_id)
        : view.authorized_destination && view.heading_matches &&
              view.destination_report_id == report_id_;
    if (!same) {
      Invalidate();
    } else if (state_ == State::kDispatching && prepared_ &&
               view.correlated_operation_id == operation_id_) {
      effect_verified_ = true;
    }
    return;
  }
  Invalidate();
  if (!view.revision) {
    return;
  }
  revision_ = view.revision;
  const bool at_goal = view.authorized_destination && view.heading_matches &&
                       view.destination_report_id == report_id_;
  if (!operation_id_ && at_goal) {
    state_ = State::kAlreadySatisfied;
    return;
  }
  const bool awaiting_effect =
      state_ == State::kDispatching || state_ == State::kVerifying;
  // An uncorrelated read completed after acceptance may have started before
  // it. Only a capture begun after the receipt can resolve that ambiguity.
  const bool causal =
      view.correlated_operation_id ||
      (state_ == State::kVerifying && read.sequence > accepted_sequence_);
  if (state_ == State::kVerifying && !causal) {
    return;
  }
  if (awaiting_effect && step_ == Step::kActivate) {
    effect_verified_ = causal && at_goal;
    TrySettle();
    return;
  }
  if (view.destination_report_id || view.authorized_destination ||
      !view.query_generation ||
      (settlement_ && !settlement_->effect_verified)) {
    return;
  }

  if (!operation_id_ && view.query_matches == false) {
    if (view.field_binding_id &&
        view.query_generation < std::numeric_limits<uint64_t>::max()) {
      prepared_ = DecisionRequest{
          attempt_id_,           read.sequence,         revision_,
          view.field_binding_id, view.query_generation, Step::kEdit};
      state_ = State::kSelecting;
    }
    return;
  }

  if (operation_id_ &&
      (step_ != Step::kEdit || view.query_generation != generation_)) {
    return;
  }
  const uint64_t binding = UniqueBinding(view, report_id_);
  if (!binding) {
    return;
  }
  prepared_ =
      DecisionRequest{attempt_id_, read.sequence,         revision_,
                      binding,     view.query_generation, Step::kActivate};
  if (awaiting_effect) {
    effect_verified_ = causal;
    TrySettle();
  } else if (state_ == State::kObserving) {
    state_ = State::kSelecting;
  }
}

bool Coordinator::BeginDispatch(const DecisionRequest& request,
                                uint64_t operation_id) {
  if (request != decision() || operation_id <= operation_id_) {
    return false;
  }
  step_ = request.step;
  // The controlled query fixture increments its generation once per edit.
  generation_ = request.query_generation + (step_ == Step::kEdit ? 1 : 0);
  operation_id_ = operation_id;
  receipt_.reset();
  Invalidate();
  state_ = State::kDispatching;
  return true;
}

void Coordinator::OnReceipt(uint64_t attempt_id,
                            uint64_t operation_id,
                            Delivery delivery) {
  if (attempt_id != attempt_id_ || !operation_id ||
      operation_id != operation_id_) {
    return;
  }
  if (receipt_) {
    // A published terminal outcome cannot be replaced by a late callback.
    // The host owns reconciliation of contradictory late evidence.
    if ((!IsTerminal() || settlement_) && *receipt_ != delivery) {
      Invalidate();
      settlement_ = Settlement{operation_id_, Delivery::kUnknown, false};
      state_ = State::kUnresolved;
    }
    return;
  }
  receipt_ = delivery;
  if (IsTerminal()) {
    return;  // Reconciliation only. Stop cannot be undone.
  }
  if (delivery != Delivery::kAccepted) {
    Invalidate();
    settlement_ = Settlement{operation_id_, delivery, false};
    state_ = delivery == Delivery::kRefusedBeforeInput ? State::kSettling
                                                       : State::kUnresolved;
    return;
  }
  state_ = State::kVerifying;
  accepted_sequence_ = sequence_;
  if (!effect_verified_) {
    prepared_.reset();
  }
  TrySettle();
}

void Coordinator::TrySettle() {
  if (state_ == State::kVerifying && effect_verified_) {
    settlement_ = Settlement{operation_id_, Delivery::kAccepted, true};
    state_ = State::kSettling;
  }
}

void Coordinator::OnSettlement(uint64_t attempt_id,
                               Settlement outcome,
                               bool persisted) {
  if (attempt_id != attempt_id_ || settlement_ != outcome) {
    return;
  }
  if (IsTerminal()) {
    // A late acknowledgement retires the record without resuming the run.
    if (persisted) {
      settlement_.reset();
    }
    return;
  }
  if (!persisted) {
    OnTimeout();
    return;
  }
  const bool verified = settlement_->effect_verified;
  settlement_.reset();
  if (!verified) {
    Stop();
  } else if (step_ == Step::kActivate) {
    Invalidate();
    state_ = State::kSucceeded;
  } else {
    state_ = prepared_ ? State::kSelecting : State::kObserving;
  }
}

void Coordinator::Stop() {
  if (IsTerminal()) {
    return;
  }
  Invalidate();
  if (state_ == State::kDispatching || state_ == State::kVerifying) {
    settlement_ =
        Settlement{operation_id_, receipt_.value_or(Delivery::kUnknown), false};
    state_ = State::kUnresolved;
  } else {
    state_ = State::kStopped;
  }
}

void Coordinator::OnTimeout() {
  if (state_ == State::kSettling) {
    Invalidate();
    state_ = State::kUnresolved;
  } else {
    Stop();
  }
}

}  // namespace magican::live_automation
