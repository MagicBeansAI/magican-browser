// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/overlay/automation_overlay_controls.h"

#include <algorithm>
#include <utility>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/notreached.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/magican/automation/url_policy.h"
#include "chrome/browser/magican/wheel/wheel_presentation.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/contents_container_view.h"
#include "chrome/browser/ui/views/frame/contents_web_view.h"
#include "chrome/grit/generated_resources.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/mojom/dialog_button.mojom-shared.h"
#include "ui/events/event.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/bubble/bubble_border.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/button/md_text_button.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/window/dialog_client_view.h"
#include "url/gurl.h"

namespace magican {

namespace {

using Action = AutomationOverlayControls::Action;
using mojom::OverlayState;
constexpr int kCornerInset = 10;

base::span<const Action> ActionsForState(
    std::optional<OverlayState> state,
    std::optional<wheel::WheelDriver> driver) {
  static constexpr Action kHeld[] = {Action::kResume, Action::kStop};
  if (driver == wheel::WheelDriver::kYou) {
    return kHeld;
  }
  if (!state) {
    return {};
  }
  static constexpr Action kRunning[] = {Action::kStop};
  static constexpr Action kPaused[] = {Action::kResume, Action::kCancel};
  static constexpr Action kWaiting[] = {Action::kCancel};
  static constexpr Action kEscalated[] = {Action::kDone, Action::kKeepTrying,
                                          Action::kCancel};
  using wheel::WheelDriver;
  if (driver == WheelDriver::kNeedsYou && *state == OverlayState::kRunning) {
    return {};
  }
  if (driver == WheelDriver::kNeedsYou && *state == OverlayState::kPaused) {
    return kWaiting;
  }
  switch (*state) {
    case OverlayState::kRunning:
      return kRunning;
    case OverlayState::kPaused:
      return kPaused;
    case OverlayState::kWaitingForInput:
    case OverlayState::kWaitingForChildren:
      return kWaiting;
    case OverlayState::kEscalated:
    case OverlayState::kLoopDetected:
      return kEscalated;
    case OverlayState::kSucceeded:
    case OverlayState::kFailed:
    case OverlayState::kCancelled:
      return {};
  }
  NOTREACHED();
}

int StatusLabel(OverlayState state) {
  switch (state) {
    case OverlayState::kRunning:
      return IDS_MAGICAN_AUTOMATION_RUNNING;
    case OverlayState::kPaused:
      return IDS_MAGICAN_AUTOMATION_PAUSED;
    case OverlayState::kWaitingForInput:
      return IDS_MAGICAN_AUTOMATION_WAITING_FOR_INPUT;
    case OverlayState::kWaitingForChildren:
      return IDS_MAGICAN_AUTOMATION_WAITING_FOR_CHILDREN;
    case OverlayState::kEscalated:
      return IDS_MAGICAN_AUTOMATION_ESCALATED;
    case OverlayState::kLoopDetected:
      return IDS_MAGICAN_AUTOMATION_LOOP_DETECTED;
    case OverlayState::kSucceeded:
    case OverlayState::kFailed:
    case OverlayState::kCancelled:
      NOTREACHED();
  }
  NOTREACHED();
}

int ButtonLabel(Action action) {
  switch (action) {
    case Action::kStop:
      return IDS_MAGICAN_AUTOMATION_STOP;
    case Action::kCancel:
      return IDS_MAGICAN_AUTOMATION_CANCEL;
    case Action::kResume:
      return IDS_MAGICAN_AUTOMATION_RESUME;
    case Action::kDone:
      return IDS_MAGICAN_AUTOMATION_DONE;
    case Action::kKeepTrying:
      return IDS_MAGICAN_AUTOMATION_KEEP_TRYING;
    case Action::kPause:
      // Wheel takeover sends this directly. There is no overlay Pause button.
      NOTREACHED();
  }
  NOTREACHED();
}

int ButtonId(Action action) {
  // Scoped to the bubble's own view hierarchy.
  return 1 + static_cast<int>(action);
}

class ControlsBubbleDelegate : public views::BubbleDialogDelegate {
 public:
  explicit ControlsBubbleDelegate(views::View* anchor)
      : views::BubbleDialogDelegate(views::BubbleAnchor(anchor),
                                    views::BubbleBorder::TOP_RIGHT) {}

  gfx::Rect GetAnchorRect() const override {
    gfx::Rect bounds = BubbleDialogDelegate::GetAnchorRect();
    if (bounds.IsEmpty()) {
      return bounds;
    }
    return gfx::Rect(bounds.right() - kCornerInset, bounds.y() + kCornerInset,
                     1, 1);
  }
};

}  // namespace

AutomationOverlayControls::AutomationOverlayControls(
    content::WebContents* contents)
    : content::WebContentsObserver(contents),
      content::WebContentsUserData<AutomationOverlayControls>(*contents) {
  if (auto* tab = tabs::TabInterface::MaybeGetFromContents(contents)) {
    activate_subscription_ = tab->RegisterDidActivate(
        base::BindRepeating(&AutomationOverlayControls::OnTabActivated,
                            weak_factory_.GetWeakPtr()));
    deactivate_subscription_ = tab->RegisterWillDeactivate(
        base::BindRepeating(&AutomationOverlayControls::OnTabDeactivating,
                            weak_factory_.GetWeakPtr()));
  }
}

AutomationOverlayControls::~AutomationOverlayControls() = default;

// static
bool AutomationOverlayControls::IsActionAllowed(
    OverlayState state,
    Action action,
    std::optional<wheel::WheelDriver> driver) {
  return std::ranges::contains(ActionsForState(state, driver), action);
}

void AutomationOverlayControls::Present(
    std::optional<OverlayState> state,
    bool enabled,
    Request request,
    std::optional<wheel::WheelDriver> driver) {
  ++revision_;
  state_ = state;
  driver_ = driver;
  enabled_ = enabled;
  request_ = std::move(request);
  if (!driver_ && ActionsForState(state_, driver_).empty()) {
    HideBubble();
    return;
  }
  ScheduleRefresh();
}

std::optional<std::u16string> AutomationOverlayControls::GetSubtitleForTesting()
    const {
  if (refresh_scheduled_ || !bubble_ || !bubble_->IsVisible()) {
    return std::nullopt;
  }
  return bubble_delegate_->GetSubtitle();
}

void AutomationOverlayControls::Clear() {
  state_.reset();
  driver_.reset();
  enabled_ = false;
  request_.Reset();
  HideBubble();
}

void AutomationOverlayControls::PrimaryPageChanged(content::Page& page) {
  // Keep the old document's controls available until a new page commits.
  HideBubble();
  ScheduleRefresh();
}

void AutomationOverlayControls::PrimaryMainFrameRenderProcessGone(
    base::TerminationStatus status) {
  HideBubble();
}

void AutomationOverlayControls::OnVisibilityChanged(
    content::Visibility visibility) {
  if (visibility == content::Visibility::HIDDEN) {
    HideBubble();
  } else {
    ScheduleRefresh();
  }
}

void AutomationOverlayControls::WebContentsDestroyed() {
  Clear();
  activate_subscription_ = {};
  deactivate_subscription_ = {};
  weak_factory_.InvalidateWeakPtrs();
}

void AutomationOverlayControls::OnTabActivated(tabs::TabInterface* tab) {
  ScheduleRefresh();
}

void AutomationOverlayControls::OnTabDeactivating(tabs::TabInterface* tab) {
  HideBubble();
}

views::View* AutomationOverlayControls::GetAnchor() const {
  content::WebContents* contents = web_contents();
  if (!contents || contents->IsBeingDestroyed() ||
      contents->GetVisibility() == content::Visibility::HIDDEN) {
    return nullptr;
  }
  content::RenderFrameHost* frame = contents->GetPrimaryMainFrame();
  if (!frame || !frame->IsActive() || !frame->IsRenderFrameLive() ||
      !frame->GetLastCommittedURL().SchemeIsHTTPOrHTTPS() ||
      automation::IsMagicianUiUrl(frame->GetLastCommittedURL())) {
    return nullptr;
  }
  auto* tab = tabs::TabInterface::MaybeGetFromContents(contents);
  if (!tab || tab->GetContents() != contents || !tab->IsActivated()) {
    return nullptr;
  }
  auto* browser = tab->GetBrowserWindowInterface();
  BrowserView* browser_view =
      browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  auto* container = browser_view
                        ? browser_view->GetContentsContainerViewFor(contents)
                        : nullptr;
  auto* anchor = container ? container->contents_view() : nullptr;
  auto* widget = anchor ? anchor->GetWidget() : nullptr;
  return widget && !widget->IsClosed() && anchor->IsDrawn() ? anchor : nullptr;
}

void AutomationOverlayControls::ScheduleRefresh() {
  if (refresh_scheduled_ || (!state_ && !driver_)) {
    return;
  }
  refresh_scheduled_ = true;
  // Tab activation can precede the contents container swap. Also keep widget
  // destruction outside a button's native event dispatch.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&AutomationOverlayControls::Refresh,
                                weak_factory_.GetWeakPtr()));
}

void AutomationOverlayControls::Refresh() {
  refresh_scheduled_ = false;
  const bool restore_focus = bubble_ && bubble_->IsActive();
  HideBubble();
  views::View* anchor = GetAnchor();
  const auto actions = ActionsForState(state_, driver_);
  if (!anchor || (!driver_ && actions.empty())) {
    return;
  }

  presented_document_ =
      web_contents()->GetPrimaryMainFrame()->GetWeakDocumentPtr();
  auto row = std::make_unique<views::View>();
  row->SetLayoutManager(std::make_unique<views::BoxLayout>(
      views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 6));
  views::View* safe_button = nullptr;
  for (Action action : actions) {
    auto button = std::make_unique<views::MdTextButton>(
        base::BindRepeating(
            &AutomationOverlayControls::OnButtonPressed,
            weak_factory_.GetWeakPtr(), BindButton(action)),
        l10n_util::GetStringUTF16(ButtonLabel(action)));
    button->SetEnabled(enabled_ && !request_.is_null());
    button->SetID(ButtonId(action));
    auto* child = row->AddChildView(std::move(button));
    if (action == Action::kStop || action == Action::kCancel) {
      safe_button = child;
    }
  }

  bubble_delegate_ = std::make_unique<ControlsBubbleDelegate>(anchor);
  bubble_delegate_->SetTitle(
      l10n_util::GetStringUTF16(IDS_MAGICAN_AUTOMATION_CONTROLS));
  const bool show_driver_label =
      driver_ && (driver_ != wheel::WheelDriver::kMagican || actions.empty());
  bubble_delegate_->SetSubtitle(l10n_util::GetStringUTF16(
      show_driver_label ? wheel::DriverLabelId(*driver_)
                        : StatusLabel(*state_)));
  bubble_delegate_->SetButtons(
      static_cast<int>(ui::mojom::DialogButton::kNone));
  bubble_delegate_->set_close_on_deactivate(false);
  bubble_delegate_->SetCanActivate(!actions.empty());
  bubble_delegate_->set_accept_events(!actions.empty());
  bubble_delegate_->set_accept_drag_drop(false);
  bubble_delegate_->SetContentsView(std::move(row));
  bubble_delegate_->SetInitiallyFocusedView(safe_button);
  bubble_ = views::BubbleDialogDelegate::CreateBubble(
      bubble_delegate_.get(),
      base::BindOnce(&AutomationOverlayControls::OnBubbleClosed,
                     weak_factory_.GetWeakPtr()));
  bubble_delegate_->TriggerInputProtection(/*force_early=*/true);
  if (restore_focus && enabled_ && !actions.empty()) {
    bubble_->Show();
  } else {
    bubble_->ShowInactive();
  }
}

void AutomationOverlayControls::HideBubble() {
  ++revision_;
  presented_document_ = {};
  // Clear the field before destroying the widget. The platform can deliver a
  // close notification while the native widget tears down.
  auto old_bubble = std::move(bubble_);
  old_bubble.reset();
  bubble_delegate_.reset();
}

void AutomationOverlayControls::OnBubbleClosed(
    views::Widget::ClosedReason reason) {
  if (!bubble_) {
    return;
  }
  HideBubble();
  if (reason == views::Widget::ClosedReason::kEscKeyPressed ||
      reason == views::Widget::ClosedReason::kCancelButtonClicked) {
    // Let Escape leave the bubble's focus. Its controls return inactive.
    ScheduleRefresh();
  }
}

void AutomationOverlayControls::OnButtonPressed(
    base::RepeatingClosure request,
    const ui::Event& event) {
  if (!bubble_delegate_ ||
      (event.IsKeyEvent() && event.AsKeyEvent()->is_repeat()) ||
      bubble_delegate_->GetDialogClientView()->IsPossiblyUnintendedInteraction(
          event, /*allow_key_events=*/true)) {
    return;
  }
  request.Run();
}

base::RepeatingClosure AutomationOverlayControls::BindButton(Action action) {
  return base::BindRepeating(&AutomationOverlayControls::RequestAction,
                             weak_factory_.GetWeakPtr(), revision_,
                             presented_document_, action);
}

void AutomationOverlayControls::RequestAction(uint64_t revision,
                                              content::WeakDocumentPtr document,
                                              Action action) {
  if (revision != revision_ || !enabled_ || !state_ || request_.is_null() ||
      !IsActionAllowed(*state_, action, driver_) || !bubble_ ||
      !bubble_->IsVisible()) {
    return;
  }
  views::View* anchor = GetAnchor();
  if (!anchor || anchor != bubble_delegate_->GetAnchorView() ||
      document.AsRenderFrameHostIfValid() !=
          web_contents()->GetPrimaryMainFrame()) {
    return;
  }
  request_.Run(action);
}

views::View* AutomationOverlayControls::GetButtonForTesting(
    Action action) const {
  auto* row = bubble_ ? bubble_->GetClientContentsView() : nullptr;
  return row && !refresh_scheduled_ ? row->GetViewByID(ButtonId(action))
                                    : nullptr;
}

base::RepeatingClosure AutomationOverlayControls::GetButtonCallbackForTesting(
    Action action) {
  return BindButton(action);
}

WEB_CONTENTS_USER_DATA_KEY_IMPL(AutomationOverlayControls);

}  // namespace magican
