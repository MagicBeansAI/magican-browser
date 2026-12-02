// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OVERLAY_AUTOMATION_OVERLAY_CONTROLS_H_
#define CHROME_BROWSER_MAGICAN_OVERLAY_AUTOMATION_OVERLAY_CONTROLS_H_

#include <stdint.h>

#include <memory>
#include <optional>
#include <string>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/magican/automation/lane_observers.h"
#include "chrome/browser/magican/wheel/wheel_state.h"
#include "chrome/common/magican/automation_overlay.mojom-shared.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "ui/views/widget/widget.h"

namespace tabs {
class TabInterface;
}

namespace ui {
class Event;
}  // namespace ui

namespace views {
class BubbleDialogDelegate;
class View;
}  // namespace views

namespace magican {

// Native controls for the active tab. Only the browser's Views buttons bind
// an action. The tab renderer has a separate, display-only channel.
class AutomationOverlayControls final
    : public content::WebContentsObserver,
      public content::WebContentsUserData<AutomationOverlayControls> {
 public:
  using Action = automation::ExecutionControlAction;
  using Request = base::RepeatingCallback<void(Action)>;

  ~AutomationOverlayControls() override;

  static bool IsActionAllowed(
      mojom::OverlayState state,
      Action action,
      std::optional<wheel::WheelDriver> driver = std::nullopt);
  void Present(std::optional<mojom::OverlayState> state,
               bool enabled,
               Request request,
               std::optional<wheel::WheelDriver> driver = std::nullopt);
  void Clear();

  std::optional<std::u16string> GetSubtitleForTesting() const;
  views::View* GetButtonForTesting(Action action) const;
  base::RepeatingClosure GetButtonCallbackForTesting(Action action);

 private:
  friend class content::WebContentsUserData<AutomationOverlayControls>;
  explicit AutomationOverlayControls(content::WebContents* contents);

  void PrimaryPageChanged(content::Page& page) override;
  void PrimaryMainFrameRenderProcessGone(
      base::TerminationStatus status) override;
  void OnVisibilityChanged(content::Visibility visibility) override;
  void WebContentsDestroyed() override;

  void OnTabActivated(tabs::TabInterface* tab);
  void OnTabDeactivating(tabs::TabInterface* tab);
  views::View* GetAnchor() const;
  void ScheduleRefresh();
  void Refresh();
  void HideBubble();
  void OnBubbleClosed(views::Widget::ClosedReason reason);
  void OnButtonPressed(base::RepeatingClosure request, const ui::Event& event);
  base::RepeatingClosure BindButton(Action action);
  void RequestAction(uint64_t revision,
                     content::WeakDocumentPtr document,
                     Action action);

  std::optional<mojom::OverlayState> state_;
  std::optional<wheel::WheelDriver> driver_;
  bool enabled_ = false;
  Request request_;
  uint64_t revision_ = 0;
  bool refresh_scheduled_ = false;
  content::WeakDocumentPtr presented_document_;
  base::CallbackListSubscription activate_subscription_;
  base::CallbackListSubscription deactivate_subscription_;

  // The delegate must outlive the widget.
  std::unique_ptr<views::BubbleDialogDelegate> bubble_delegate_;
  std::unique_ptr<views::Widget> bubble_;
  base::WeakPtrFactory<AutomationOverlayControls> weak_factory_{this};

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_OVERLAY_AUTOMATION_OVERLAY_CONTROLS_H_
