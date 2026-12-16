// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_INPUT_GATE_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_INPUT_GATE_H_

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace magican::live_automation {

// One gate per verified owner, used only on the local input sequence. These
// records model trusted local bindings. They are not a wire format.
class InputGate {
 public:
  using TimePoint = std::chrono::steady_clock::time_point;

  struct Owner {
    uint64_t attempt_id = 0;
    uint64_t owner_epoch = 0;
    bool operator==(const Owner&) const = default;
  };

  struct Target {
    uint64_t handle = 0;
    uint64_t tab_id = 0;
    uint64_t document_epoch = 0;
    uint64_t node_id = 0;
    uint64_t facts_revision = 0;
    bool operator==(const Target&) const = default;
  };

  enum class Kind { kUnknown, kEdit, kActivate };

  struct Call {
    Kind kind = Kind::kUnknown;
    Target target;
    std::string argument;  // Exact fixture query or report identifier.
    uint64_t expected_effect = 0;
    bool operator==(const Call&) const = default;
  };

  struct Request {
    Owner owner;
    uint64_t request_id = 0;
    uint64_t dependency_revision = 0;
    uint64_t policy_revision = 0;
    Call call;
    bool operator==(const Request&) const = default;
  };

  // Supplied only after host intent persistence. All deadlines use the
  // browser's local clock, including any shorter limit on this permit.
  struct Permit {
    Request request;
    uint64_t operation_id = 0;
    TimePoint expires_at;
  };

  enum class Result {
    kAdmitted,            // Consumed. Handoff may occur once, immediately.
    kPending,             // Already reserved. Preserve the first disposition.
    kRefusedBeforeInput,  // Reserved but unused. Requires settlement.
    kRejected,            // Unrelated or obsolete. No claim about delivery.
  };

  explicit InputGate(Owner owner);
  InputGate(const InputGate&) = delete;
  InputGate& operator=(const InputGate&) = delete;
  ~InputGate();

  bool BeginRequest(const Request& request, TimePoint deadline);

  // Recheck trusted current bindings after arming the effect condition.
  // No posting or yielding between kAdmitted and the local handoff.
  [[nodiscard]] Result TryConsume(const Permit& permit,
                                  const Request& current,
                                  TimePoint now);

  // Cancel the current selection locally. Resolve the issuance race through
  // ConfirmNeverIssued or by settling a late, unused permit.
  void Invalidate();
  bool ConfirmNeverIssued(Owner owner, uint64_t request_id);
  bool AcknowledgeSettlement(Owner owner, uint64_t operation_id);

  // Permanently retire this epoch on Stop, takeover or loss of authority.
  // Pending operations can still be reconciled.
  void Stop();
  bool stopped() const { return stopped_; }
  bool CanReserve(const Permit& permit) const;

 private:
  enum class Phase { kIdle, kSelecting, kInvalidated, kUnsettled };

  const Owner owner_;
  bool stopped_ = false;
  Phase phase_ = Phase::kIdle;
  uint64_t tab_id_ = 0;
  uint64_t last_request_id_ = 0;
  uint64_t last_operation_id_ = 0;
  std::optional<Request> request_;
  TimePoint deadline_;
};

}  // namespace magican::live_automation

#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_INPUT_GATE_H_
