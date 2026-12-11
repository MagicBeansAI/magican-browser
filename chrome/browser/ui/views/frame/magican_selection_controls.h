// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_FRAME_MAGICAN_SELECTION_CONTROLS_H_
#define CHROME_BROWSER_UI_VIEWS_FRAME_MAGICAN_SELECTION_CONTROLS_H_

#include <memory>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/memory/raw_ref.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/everyday_magic/em_moment.h"
#include "chrome/browser/magican/everyday_magic/em_selection_result.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/events/event_observer.h"
#include "ui/gfx/geometry/rect.h"

class BrowserView;

namespace content {
class RenderFrameHost;
class RenderWidgetHostView;
}

namespace views {
class EventMonitor;
class Widget;
}

namespace magican::em {

// The direct Ask/Save actions that get first use of a selection. The
// window owns the popup, and its actions redeem the same primary document
// and selection bounds that were shown.
class MagicanSelectionControls : public ui::EventObserver,
                                 private content::WebContentsObserver {
 public:
  explicit MagicanSelectionControls(BrowserView& browser_view);
  ~MagicanSelectionControls() override;

 private:
  void OnSelection(content::WeakDocumentPtr document,
                   const SelectionResult& result);
  void OnEvent(const ui::Event& event) override;
  void DidFinishNavigation(content::NavigationHandle* navigation) override;
  void DOMContentLoaded(content::RenderFrameHost* frame) override;
  void Show(content::RenderFrameHost& frame, std::string moment);
  void OnSelectionBoundsChanged(content::RenderWidgetHostView* view);
  void ShowShimmer();
  void ShowResult();
  void CloseResult();
  void ReleaseResult();
  void PushResult();
  void OnCaptureStateChanged();
  void OnPendingTimeout();
  void Dismiss();
  void PostAction(bool save);
  void PerformAction(std::string moment, bool save);
  content::RenderFrameHost* CurrentFrame() const;
  gfx::Rect ResultBounds(content::RenderFrameHost& frame) const;

  const raw_ref<BrowserView> browser_view_;
  base::CallbackListSubscription subscription_;
  base::CallbackListSubscription capture_subscription_;
  base::CallbackListSubscription bounds_subscription_;
  content::WeakDocumentPtr document_;
  std::string moment_;
  gfx::Rect selection_bounds_;
  std::vector<gfx::Rect> line_rects_;
  std::vector<SelectionOffer> offers_;
  int candidates_ = 0;
  int picked_ = 0;
  bool empty_ = false;
  bool hold_ = false;
  bool offer_open_ = false;
  bool notice_ready_ = false;
  bool result_reserved_ = false;
  Loudness loudness_ = Loudness::kGraded;
  base::TimeTicks selected_at_;
  base::OneShotTimer shimmer_timer_;
  base::OneShotTimer shimmer_hide_timer_;
  base::OneShotTimer pending_timer_;
  std::unique_ptr<views::Widget> shimmer_;
  std::unique_ptr<views::Widget> chip_;
  std::unique_ptr<views::Widget> menu_;
  std::unique_ptr<views::EventMonitor> monitor_;
  base::WeakPtrFactory<MagicanSelectionControls> weak_factory_{this};
};

}  // namespace magican::em

#endif  // CHROME_BROWSER_UI_VIEWS_FRAME_MAGICAN_SELECTION_CONTROLS_H_
