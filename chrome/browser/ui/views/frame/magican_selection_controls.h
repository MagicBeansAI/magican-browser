// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_FRAME_MAGICAN_SELECTION_CONTROLS_H_
#define CHROME_BROWSER_UI_VIEWS_FRAME_MAGICAN_SELECTION_CONTROLS_H_

#include <memory>
#include <string>

#include "base/callback_list.h"
#include "base/memory/raw_ref.h"
#include "base/memory/weak_ptr.h"
#include "content/public/browser/weak_document_ptr.h"
#include "ui/events/event_observer.h"
#include "ui/gfx/geometry/rect.h"

class BrowserView;

namespace content {
class RenderFrameHost;
}

namespace views {
class EventMonitor;
class Widget;
}

namespace magican::em {

struct SelectionResult;

// The direct Ask/Save actions that get first use of a selection. The
// window owns the popup, and its actions redeem the same primary document
// and selection bounds that were shown.
class MagicanSelectionControls : public ui::EventObserver {
 public:
  explicit MagicanSelectionControls(BrowserView& browser_view);
  ~MagicanSelectionControls() override;

 private:
  void OnSelection(content::WeakDocumentPtr document,
                   const SelectionResult& result);
  void OnEvent(const ui::Event& event) override;
  void Show(content::RenderFrameHost& frame, std::string moment);
  void Dismiss();
  void PostAction(bool save);
  void PerformAction(std::string moment, bool save);
  content::RenderFrameHost* CurrentFrame() const;

  const raw_ref<BrowserView> browser_view_;
  base::CallbackListSubscription subscription_;
  content::WeakDocumentPtr document_;
  std::string moment_;
  gfx::Rect selection_bounds_;
  std::unique_ptr<views::Widget> menu_;
  std::unique_ptr<views::EventMonitor> monitor_;
  base::WeakPtrFactory<MagicanSelectionControls> weak_factory_{this};
};

}  // namespace magican::em

#endif  // CHROME_BROWSER_UI_VIEWS_FRAME_MAGICAN_SELECTION_CONTROLS_H_
