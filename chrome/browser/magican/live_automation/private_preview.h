// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_PRIVATE_PREVIEW_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_PRIVATE_PREVIEW_H_

#include "chrome/browser/magican/automation/automation_session.h"
#include "chrome/browser/magican/live_automation/input_gate.h"
#include "chrome/browser/magican/live_automation/report_observer.h"

namespace magican::live_automation {

// Test-only owner of one already authenticated, dedicated browser.sock
// session. No registration on the ordinary server. The isolated connection
// routes only deframed preview messages here after its existing hello.
class PrivatePreview {
 public:
  using Scope = ReportObserver::Scope;
  using TimePoint = ReportObserver::TimePoint;
  PrivatePreview(std::unique_ptr<automation::AutomationSession> session,
                 automation::AutomationSession::SendCancellableCallback writer,
                 content::WebContents& tab,
                 Scope scope,
                 TimePoint deadline,
                 ReportObserver::Authority authority,
                 bool rehearsal = false);
  ~PrivatePreview();

  bool Offer();
  void OnMessage(std::string_view frame);
  bool VerifiedMatch();
  // Rehearsal succeeds only after a verified reservation has been echoed
  // back by the peer. This never grants input authority.
  bool Settled();
  bool Active();
  // Required on EOF, Stop, takeover, policy change and connection loss.
  void Stop();

 private:
  bool Current();
  bool Send(Scope owner, std::string payload);
  bool SendUnused();
  void Revoke();

  std::unique_ptr<automation::AutomationSession> session_;
  const Scope scope_;
  const TimePoint deadline_;
  const ReportObserver::Authority authority_;
  const content::WeakDocumentPtr document_;
  const std::string token_;
  const bool rehearsal_;
  InputGate refusal_gate_;
  scoped_refptr<automation::TabOutputCancellation> cancellation_;
  scoped_refptr<automation::TabOutputCancellation> privacy_;
  bool offered_ = false;
  bool reservation_pending_ = false;
  bool unused_sent_ = false;
  bool settled_ = false;
  base::OneShotTimer timer_;
  std::unique_ptr<ReportObserver> observer_;
};

}  // namespace magican::live_automation

#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_PRIVATE_PREVIEW_H_
