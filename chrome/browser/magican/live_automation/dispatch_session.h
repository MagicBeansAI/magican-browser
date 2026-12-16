// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_DISPATCH_SESSION_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_DISPATCH_SESSION_H_

#include <string>

#include "chrome/browser/magican/live_automation/coordinator.h"
#include "chrome/browser/magican/live_automation/input_gate.h"

namespace magican::live_automation {

// Single serialized entry point for adapters. Only the coordinator's immutable
// view escapes. Local observations and authority come from trusted adapters.
class DispatchSession {
 public:
  // Immutable, trusted fixture grant. Omit for observation-only sessions.
  struct Grant {
    uint64_t tab_id;
    uint64_t policy_revision;
    std::string query;
    std::string report_argument;
    InputGate::TimePoint deadline;
  };
  DispatchSession(InputGate::Owner owner,
                  uint64_t report_id,
                  std::optional<Grant> grant = std::nullopt);
  std::optional<Settlement> settlement() const;
  const Coordinator& coordinator() const { return coordinator_; }
  // One outstanding capture and one coalesced refresh. A zero token means
  // no work. Complete every issued token, including a cancelled capture
  // (empty observation). Unrelated hints never schedule a read.
  ReadToken TakeRead();
  void RequestRefresh() { dirty_ = true; }
  void OnObservation(ReadToken token, const Observation& view);
  void Invalidate();
  void Stop();
  void OnTimeout();

  [[nodiscard]] bool BeginRequest(const InputGate::Request& request,
                                  InputGate::TimePoint deadline);
  bool ConfirmNeverIssued(InputGate::Owner owner, uint64_t request_id);
  // Only kAdmitted permits an immediate handoff. A refusal must still be
  // settled, including an unused permit for a cancelled selection.
  [[nodiscard]] InputGate::Result Dispatch(const InputGate::Permit& permit,
                                           const InputGate::Request& current,
                                           InputGate::TimePoint now);
  void OnReceipt(InputGate::Owner owner, uint64_t operation, Delivery delivery);
  void OnSettlement(InputGate::Owner owner, Settlement outcome, bool persisted);

 private:
  void Synchronize();

  const InputGate::Owner owner_;
  const uint64_t report_id_;
  const std::optional<Grant> grant_;
  Coordinator coordinator_;
  InputGate gate_;
  std::optional<DecisionRequest> requested_;
  std::optional<Settlement> unused_;
  bool dirty_ = true;
  std::optional<ReadToken> capture_;
};

}  // namespace magican::live_automation

#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_DISPATCH_SESSION_H_
