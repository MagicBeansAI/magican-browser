// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_COORDINATOR_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_COORDINATOR_H_

#include <cstdint>
#include <optional>
#include <span>

namespace magican::live_automation {

enum class Step { kEdit, kActivate };
enum class Delivery { kAccepted, kRefusedBeforeInput, kUnknown };

struct ReadToken {
  uint64_t attempt_id;
  uint64_t sequence;
  bool operator==(const ReadToken&) const = default;
};

struct ReportRow {
  uint64_t report_id;
  // Zero if the control cannot be bound or is not actionable.
  uint64_t binding_id;
};

// A scoped fixture projection. The adapter increments revision on material
// changes only. Rows are borrowed for the duration of OnObservation.
struct Observation {
  uint64_t revision = 0;
  // Nonzero only with proof that this observation follows that operation.
  uint64_t correlated_operation_id = 0;
  uint64_t field_binding_id = 0;
  uint64_t query_generation = 0;
  // Withheld or unreadable values never authorize an edit.
  std::optional<bool> query_matches;
  bool results_complete = false;
  std::span<const ReportRow> rows;
  uint64_t destination_report_id = 0;
  bool authorized_destination = false;
  bool heading_matches = false;
};

struct DecisionRequest {
  uint64_t attempt_id;
  uint64_t request_id;
  uint64_t revision;
  uint64_t binding_id;
  uint64_t query_generation;
  Step step;
  bool operator==(const DecisionRequest&) const = default;
};

struct Settlement {
  uint64_t operation_id;
  Delivery delivery;
  bool effect_verified;
  bool operator==(const Settlement&) const = default;
};

// One serialized, already authorized attempt. Events are supplied by the
// caller. The coordinator performs no I/O and retains no surface references.
class Coordinator {
 public:
  enum class State {
    kObserving,
    kSelecting,
    kDispatching,
    kVerifying,
    kSettling,
    kAlreadySatisfied,
    kSucceeded,
    kStopped,
    kUnresolved,
  };

  Coordinator(uint64_t attempt_id, uint64_t report_id);
  Coordinator(const Coordinator&) = delete;
  Coordinator& operator=(const Coordinator&) = delete;

  // Stamp at capture start. Invalidation retires any outstanding capture
  // and binding immediately, even if identical facts reappear later.
  ReadToken BeginRead();
  void OnObservation(ReadToken read, const Observation& view);
  void Invalidate();

  // On a matching, journaled host reply, arm verification before calling
  // the independent final input gate. Only a true return admits a gate call.
  [[nodiscard]] bool BeginDispatch(const DecisionRequest& request,
                                   uint64_t operation_id);
  void OnReceipt(uint64_t attempt_id, uint64_t operation_id, Delivery delivery);
  void OnSettlement(uint64_t attempt_id, Settlement outcome, bool persisted);
  void Stop();
  void OnTimeout();

  State state() const { return state_; }
  // Preparation is local. Only decision() may be sent to the host.
  std::optional<DecisionRequest> prepared() const { return prepared_; }
  std::optional<DecisionRequest> decision() const {
    return state_ == State::kSelecting ? prepared_ : std::nullopt;
  }
  std::optional<Settlement> settlement() const { return settlement_; }
  std::optional<Delivery> receipt() const { return receipt_; }

 private:
  bool IsTerminal() const;
  void TrySettle();

  const uint64_t attempt_id_;
  const uint64_t report_id_;
  State state_ = State::kObserving;
  Step step_ = Step::kEdit;
  uint64_t sequence_ = 0;
  uint64_t revision_ = 0;
  uint64_t generation_ = 0;
  uint64_t operation_id_ = 0;
  uint64_t accepted_sequence_ = 0;
  bool effect_verified_ = false;
  std::optional<ReadToken> pending_read_;
  std::optional<DecisionRequest> prepared_;
  std::optional<Delivery> receipt_;
  std::optional<Settlement> settlement_;
};

}  // namespace magican::live_automation

#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_COORDINATOR_H_
