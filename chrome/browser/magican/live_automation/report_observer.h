// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_REPORT_OBSERVER_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_REPORT_OBSERVER_H_

#include <memory>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/live_automation/input_gate.h"
#include "chrome/browser/magican/live_automation/preview_channel.h"
#include "chrome/browser/magican/live_automation/projection_state.h"
#include "chrome/browser/magican/live_automation/report_projection.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/accessibility/ax_tree_id.h"

namespace content {
class ScopedAccessibilityMode;
}

namespace magican::live_automation {

// UI sequence only. The owner checks the exact tab, lane, permitted fixture
// origin, peer, policy and No-AI state. It must also call Stop on revocation.
// Callbacks are synchronous, non-reentrant and must not destroy this object.
class ReportObserver final : public content::WebContentsObserver {
 public:
  using Scope = DecisionPreview::Scope;
  using TimePoint = DecisionPreview::TimePoint;
  using Authority = base::RepeatingCallback<bool(content::WebContents&, Scope)>;
  using Sender = base::RepeatingCallback<bool(Scope, std::string)>;

  ReportObserver(content::WebContents& tab, Scope owner, TimePoint deadline,
                 std::string_view capability, std::string_view session,
                 Authority authority, Sender send, base::OnceClosure revoke);
  ~ReportObserver() override;
  void Stop();
  // A selection match is provisional until Blink confirms the target on
  // the same observation. Neither result permits input.
  bool MatchCurrent();
  bool RehearseRefusal(InputGate& gate);
  bool VerifiedMatch();
  DecisionPreview::Result Receive(Scope sender, std::string_view bytes);

 private:
  bool Current();
  void Schedule();
  void InvalidateBinding();
  void PrivacyChanged(base::WeakPtr<content::WebContents> tab);
  void Refresh();
  void Pump();
  void OnHit(uint64_t revision, bool hit);
  void DidStartNavigation(content::NavigationHandle* navigation) override;
  void DidFinishNavigation(content::NavigationHandle* navigation) override;
  void PrimaryPageChanged(content::Page&) override;
  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus) override;
  void WebContentsDestroyed() override;
  void AXTreeIDForMainFrameHasChanged() override;
  void AccessibilityEventReceived(const ui::AXUpdatesAndEvents& bundle) override;
  void AccessibilityLocationChangesReceived(
      const ui::AXTreeID& tree, ui::AXLocationAndScrollUpdates&) override;

  const Scope owner_;
  const TimePoint deadline_;
  Authority authority_;
  Sender send_;
  base::OnceClosure revoke_;
  PreviewChannel channel_;
  content::WeakDocumentPtr document_;
  ui::AXTreeID tree_;
  std::unique_ptr<content::ScopedAccessibilityMode> mode_;
  base::OneShotTimer timer_;
  base::CallbackListSubscription privacy_;
  ProjectionState<ReportProjection> state_;
  int32_t matched_node_ = 0;
  uint64_t matched_revision_ = 0;
  uint64_t verified_revision_ = 0;
  uint64_t latest_generation_ = 0;
  bool latest_matches_ = false;
  bool scheduled_ = false;
  bool stopped_ = false;
  base::WeakPtrFactory<ReportObserver> weak_{this};
};

}  // namespace magican::live_automation

#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_REPORT_OBSERVER_H_
