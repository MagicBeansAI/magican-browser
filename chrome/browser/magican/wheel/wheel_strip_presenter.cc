// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_strip_presenter.h"

#include <utility>

#include "base/functional/bind.h"
#include "chrome/browser/magican/automation/automation_service.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/wheel/foreign_devtools_state.h"
#include "chrome/browser/magican/wheel/wheel_controller.h"
#include "chrome/browser/magican/wheel/wheel_state.h"
#include "chrome/browser/magican/wheel/wheel_strip_view.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"

namespace magican::wheel {

WheelStripPresenter::WheelStripPresenter(BrowserWindowInterface* browser,
                                         views::View* anchor)
    : browser_(browser), anchor_(anchor) {
  // A framed window would paint a title bar over this strip, and Show()
  // would take activation. Take over stays disabled while the browser window
  // is inactive, so the strip stays inactive until the button is clicked.
  SetCanResize(false);
  SetCanMaximize(false);
  SetCanMinimize(false);
  SetShowCloseButton(false);
  SetShowTitle(false);
  SetTitle(u"Wheel");
  if (browser_) {
    // The strip can change even when the toolbar's bounds are unchanged.
    auto refresh = base::BindRepeating(
        [](WheelStripPresenter* presenter, BrowserWindowInterface*) {
          presenter->Refresh();
        },
        base::Unretained(this));
    active_tab_subscription_ = browser_->RegisterActiveTabDidChange(refresh);
    window_activated_ = browser_->RegisterDidBecomeActive(refresh);
    window_deactivated_ = browser_->RegisterDidBecomeInactive(refresh);
  }
}

WheelStripPresenter::~WheelStripPresenter() {
  active_tab_subscription_ = {};
  window_activated_ = {};
  window_deactivated_ = {};
  control_connection_ = {};
  wheel_watch_.reset();
  foreign_subscription_ = {};
  if (observing_status_) {
    if (automation::BrowserAutomationHost* host =
            automation::GetBrowserAutomationHost()) {
      host->registry().observers().RemoveStatusObserver(this);
    }
    observing_status_ = false;
  }
  // The widget owns the contents view. Clear the pointer before that view
  // is freed, or the raw_ptr is dangling when this object finishes.
  strip_ = nullptr;
  widget_.reset();
}

bool WheelStripPresenter::CanActivate() const {
  // A click must leave the browser window key. Take over checks that
  // window after the click, and an activatable strip would be key first.
  return false;
}

void WheelStripPresenter::OnToolbarLaidOut() {
  Refresh();
}

void WheelStripPresenter::OnLaneStatusChanged(
    const automation::LaneStatus& status) {
  Refresh();
}

void WheelStripPresenter::OnLaneStatusCleared(const std::string& lane) {
  Refresh();
}

void WheelStripPresenter::OnLaneRevoked(const std::string& lane) {
  Refresh();
}

void WheelStripPresenter::OnLaneRunEnded(const std::string& lane) {
  Refresh();
}

void WheelStripPresenter::EnsureStatusObserver() {
  if (observing_status_) {
    return;
  }
  automation::BrowserAutomationHost* host =
      automation::GetBrowserAutomationHost();
  if (!host) {
    return;
  }
  host->registry().observers().AddStatusObserver(this);
  control_connection_ = host->AddControlConnectionObserver(base::BindRepeating(
      [](WheelStripPresenter* presenter, bool) { presenter->Refresh(); },
      base::Unretained(this)));
  observing_status_ = true;
}

void WheelStripPresenter::WatchTab(automation::TabKey tab) {
  if (wheel_watch_ && tab_key_ == tab) {
    return;
  }
  // The first snapshot is delivered before WatchWheel returns. Refresh ignores
  // that re-entry and then reads the provider itself.
  wheel_watch_ = std::make_unique<WheelStateObservation>(
      tab, base::BindRepeating(
               [](WheelStripPresenter* presenter, WheelSnapshot) {
                 presenter->OnWheelChanged();
               },
               base::Unretained(this)));
}

bool WheelStripPresenter::WatchForeignControl(content::WebContents* contents) {
  if (!contents || contents->IsBeingDestroyed()) {
    foreign_subscription_ = {};
    foreign_contents_.reset();
    return false;
  }
  auto* state = ForeignDevToolsState::GetOrCreateForWebContents(contents);
  if (foreign_contents_.get() != contents) {
    foreign_subscription_ = state->RegisterChangedCallback(base::BindRepeating(
        &WheelStripPresenter::Refresh, base::Unretained(this)));
    foreign_contents_ = contents->GetWeakPtr();
  }
  return state->attached();
}

void WheelStripPresenter::OnWheelChanged() {
  Refresh();
}

gfx::Rect WheelStripPresenter::StripBounds() const {
  if (!anchor_) {
    return gfx::Rect();
  }
  const gfx::Rect toolbar = anchor_->GetBoundsInScreen();
  if (toolbar.IsEmpty()) {
    return gfx::Rect();
  }
  const int rows =
      decision_.foreign_control && !decision_.message.empty() ? 2 : 1;
  return gfx::Rect(toolbar.x(), toolbar.bottom(), toolbar.width(),
                   rows * kWheelStripRowHeight);
}

void WheelStripPresenter::EnsureWidget() {
  if (widget_ || !anchor_ || !anchor_->GetWidget()) {
    return;
  }
  auto strip = std::make_unique<WheelStripView>(base::BindRepeating(
      &WheelStripPresenter::OnStripCall, base::Unretained(this)));
  strip_ = SetContentsView(std::move(strip));

  widget_ = std::make_unique<views::Widget>();
  views::Widget::InitParams params(
      views::Widget::InitParams::CLIENT_OWNS_WIDGET,
      views::Widget::InitParams::TYPE_POPUP);
  params.delegate = this;
  params.child = true;
  params.activatable = views::Widget::InitParams::Activatable::kNo;
  params.shadow_type = views::Widget::InitParams::ShadowType::kNone;
  params.name = "WheelStrip";
  params.parent = anchor_->GetWidget()->GetNativeView();
  params.bounds = StripBounds();
  widget_->Init(std::move(params));
  widget_->MakeCloseSynchronous(
      base::BindOnce([](views::Widget::ClosedReason) {}));
}

void WheelStripPresenter::Refresh() {
  if (refreshing_) {
    return;
  }
  refreshing_ = true;
  EnsureStatusObserver();

  WheelStripInput input;
  input.wheel_ui_enabled = IsWheelUiEnabled();
  input.provider_installed = HasWheelStateProvider();
  target_.reset();
  tabs::TabInterface* tab =
      browser_ ? browser_->GetActiveTabInterface() : nullptr;
  input.foreign_control = WatchForeignControl(
      input.wheel_ui_enabled && tab ? tab->GetContents() : nullptr);
  if (tab) {
    const automation::TabKey key = tab->GetHandle().raw_value();
    input.window_active = browser_->IsActive();
    input.tab_visible = tab->IsVisible();
    WatchTab(key);
    tab_key_ = key;
    const WheelSnapshot snapshot = ReadWheelState(key);
    input.driver = snapshot.driver;
    input.resume_pending = snapshot.resume_pending;
    if (automation::BrowserAutomationHost* host =
            automation::GetBrowserAutomationHost()) {
      input.control_connected = host->HasControlConnection();
      WheelController* controller = host->wheel_controller();
      if (controller) {
        input.user_hold = controller->HasUserHold(key);
        input.sign_in_handoff = controller->IsSignInHandoffTab(key);
      }
      if (std::optional<std::string> lane = host->registry().LaneOf(key);
          lane && host->registry().RunIsOpen(*lane)) {
        target_ = WheelStripTarget{key, snapshot.revision, *lane, {}};
        if (const automation::LaneStatus* status =
                host->registry().observers().GetStatus(*lane)) {
          target_->execution_id = status->execution_id;
          input.resume_available = controller && controller->CanRequestResume(
                                                      key, *lane,
                                                      status->execution_id);
          if (status->submission_request_id &&
              !status->submission_request_id->empty()) {
            input.submission_request_id = status->submission_request_id;
          }
        }
      }
    }
  } else {
    wheel_watch_.reset();
    tab_key_.reset();
  }

  decision_ = DecideWheelStrip(input);
  if (!StripBounds().IsEmpty()) {
    EnsureWidget();
  }
  if (widget_ && strip_) {
    const Profile* profile = browser_ ? browser_->GetProfile() : nullptr;
    strip_->SetMotionLevel(
        motion::MotionLevelFor(profile ? profile->GetPrefs() : nullptr));
    strip_->SetDecision(decision_);
    const gfx::Rect bounds = StripBounds();
    if (!bounds.IsEmpty()) {
      widget_->SetBounds(bounds);
    }
    const bool show = decision_.visible && !bounds.IsEmpty();
    if (show && !widget_->IsVisible()) {
      widget_->ShowInactive();
    } else if (!show && widget_->IsVisible()) {
      widget_->Hide();
    }
  }
  refreshing_ = false;
}

void WheelStripPresenter::OnStripCall(WheelStripCall requested) {
  const auto clicked_target = target_;
  Refresh();
  if (!clicked_target || clicked_target != target_ ||
      CallFor(decision_) != requested) {
    return;
  }
  automation::BrowserAutomationHost* host =
      automation::GetBrowserAutomationHost();
  if (!host || !host->wheel_controller()) {
    return;
  }
  WheelController* controller = host->wheel_controller();
  if (requested == WheelStripCall::kTakeOver) {
    const auto key = clicked_target->tab;
    controller->TakeWheelOnUserInput(key);
    if (controller->HasUserHold(key)) {
      host->HandOffPresentationTab(key);
    }
  } else if (requested == WheelStripCall::kResume) {
    host->RequestExecutionControl(clicked_target->lane,
                                  clicked_target->execution_id, "resume",
                                  clicked_target->tab);
  }
  Refresh();
}

}  // namespace magican::wheel
