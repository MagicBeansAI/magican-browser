// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_DECISION_PREVIEW_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_DECISION_PREVIEW_H_

#include "chrome/browser/magican/live_automation/dispatch_session.h"

namespace magican::live_automation {

// Scripted decision-only adapter. No input, permit or wire API. The caller
// derives the scope from a verified private connection, never a reply body.
class DecisionPreview {
 public:
  using TimePoint = InputGate::TimePoint;
  struct Scope {
    InputGate::Owner owner;
    uint64_t connection;
    uint64_t instruction_revision;
    uint64_t policy_revision;
    // Pin a single authorized primary document for this read-only preview.
    uint64_t tab;
    uint64_t primary_frame;
    uint64_t document_epoch;
    uint64_t route_revision;
    bool operator==(const Scope&) const = default;
  };

  // One opaque choice for the immutable fixture goal. Never send Target,
  // raw page text, node identity, local clock values or connection IDs.
  struct Choice {
    uint64_t request_id;
    uint64_t revision;
    uint64_t handle;
    Step step;
    bool operator==(const Choice&) const = default;
  };

  enum class Result { kIgnored, kStale, kDeclined, kMatched };

  DecisionPreview(Scope scope, uint64_t report_id, TimePoint deadline);
  // Tokens are local to an owner and document, including on reconnect.
  struct Capture {
    Scope scope;
    ReadToken read;
  };
  enum class Change { kUnrelated, kRelevant, kCoverageLost };
  void OnChange(Scope current, TimePoint now, Change change);
  std::optional<Capture> TakeRead(Scope current, TimePoint now);
  void OnObservation(Scope current, TimePoint now, Capture capture,
                     const Observation& view);
  // Poll on the owning sequence even when an adapter never replies.
  void OnTimer(Scope current, TimePoint now);
  // An invalidated request still occupies the slot until Magician resolves
  // cancellation or replies. This is a read-only request, never a permit.
  std::optional<uint64_t> Cancellation(Scope current, TimePoint now);
  void Stop();
  std::optional<Choice> Select(Scope current, TimePoint now);
  // Local binding only. Never derive the request from a remote reply.
  std::optional<DecisionRequest> CurrentDecision() const {
    return session_.coordinator().decision();
  }
  // An empty choice is a refusal. A match is diagnostic only.
  Result OnReply(Scope current, Scope sender, uint64_t request_id,
                 std::optional<Choice> choice, TimePoint now);

 private:
  bool Active(Scope current, TimePoint now);
  const Scope scope_;
  const TimePoint deadline_;
  DispatchSession session_;
  std::optional<DecisionRequest> pending_;
  uint64_t last_request_ = 0;
};

}  // namespace magican::live_automation

#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_DECISION_PREVIEW_H_
