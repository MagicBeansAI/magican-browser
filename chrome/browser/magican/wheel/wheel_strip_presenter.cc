// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_strip_presenter.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/strings/escape.h"
#include "chrome/browser/magican/automation/automation_service.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/wheel/foreign_devtools_state.h"
#include "chrome/browser/magican/wheel/wheel_controller.h"
#include "chrome/browser/magican/wheel/wheel_state.h"
#include "chrome/browser/magican/wheel/wheel_strip_view.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/alert/tab_alert_controller.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/views/view.h"
#include "url/gurl.h"

namespace magican::wheel {

WheelStripPresenter::WheelStripPresenter(
    BrowserWindowInterface* browser,
    views::View* parent,
    base::RepeatingCallback<bool()> runs_notifier_available,
    base::RepeatingCallback<void(const std::string&)> open_runs_item)
    : browser_(browser),
      runs_notifier_available_(std::move(runs_notifier_available)),
      open_runs_item_(std::move(open_runs_item)) {
  strip_.SetView(parent->AddChildView(std::make_unique<WheelStripView>(
      base::BindRepeating(&WheelStripPresenter::OnStripCall,
                          weak_factory_.GetWeakPtr()))));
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
  live_media_capture_ = {};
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

void WheelStripPresenter::SetCaptureStatus(std::u16string status,
                                           std::u16string scope,
                                           WheelEarCapture ear) {
  auto* tab = browser_ ? browser_->GetActiveTabInterface() : nullptr;
  const auto key = tab ? std::optional<automation::TabKey>(
                             tab->GetHandle().raw_value())
                       : std::nullopt;
  if (capture_tab_ == key && capture_status_ == status &&
      capture_scope_ == scope && ear_capture_ == ear) {
    return;
  }
  capture_tab_ = key;
  capture_status_ = std::move(status);
  capture_scope_ = std::move(scope);
  ear_capture_ = ear;
  Refresh();
}

void WheelStripPresenter::SetCaptureControls(bool paused,
                                             base::RepeatingClosure toggle,
                                             base::RepeatingClosure stop,
                                             base::RepeatingClosure open_notes,
                                             std::u16string_view toggle_label,
                                             std::u16string_view stop_label) {
  capture_open_notes_ = std::move(open_notes);
  capture_notes_retry_ = false;
  capture_toggle_label_ = toggle_label;
  capture_stop_label_ = stop_label;
  capture_paused_ = paused;
  capture_toggle_ = std::move(toggle);
  capture_stop_ = std::move(stop);
  Refresh();
}

void WheelStripPresenter::SetCapturePick(base::RepeatingClosure pick_region) {
  capture_pick_ = std::move(pick_region);
  Refresh();
}

void WheelStripPresenter::SetCaptureNotesResult(bool opened) {
  capture_notes_retry_ = !opened;
  Refresh();
  if (!opened) {
    if (auto* strip = static_cast<WheelStripView*>(strip_.view())) {
      strip->AnnounceCaptureNotesUnavailable();
    }
  }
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
  bool live_capture = false;
  if (tab) {
    const automation::TabKey key = tab->GetHandle().raw_value();
    input.window_active = browser_->IsActive();
    input.tab_visible = tab->IsVisible();
    if (auto* alerts = tabs::TabAlertController::From(tab)) {
      if (tab_key_ != key || !live_media_capture_) {
        live_media_capture_ = alerts->ObserveLiveMediaCapture(base::BindRepeating(
            [](base::WeakPtr<WheelStripPresenter> presenter, bool) {
              if (presenter) {
                presenter->Refresh();
              }
            },
            weak_factory_.GetWeakPtr()));
      }
      live_capture = alerts->HasLiveMediaCapture();
    } else {
      live_media_capture_ = {};
    }
    WatchTab(key);
    tab_key_ = key;
    const WheelSnapshot snapshot = ReadWheelState(key);
    input.driver = snapshot.driver;
    input.peer_name = snapshot.peer_name;
    input.peer_release_available = snapshot.peer_release_available;
    input.peer_takeover_state = snapshot.peer_takeover_state;
    input.tutor = snapshot.tutor;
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
        target_ =
            WheelStripTarget{key, snapshot.revision, *lane, {}, std::nullopt,
                             std::nullopt};
        if (const automation::LaneStatus* status =
                host->registry().observers().GetStatus(*lane)) {
          target_->execution_id = status->execution_id;
          input.resume_available = controller && controller->CanRequestResume(
                                                      key, *lane,
                                                      status->execution_id);
          if (status->submission_request_id &&
              !status->submission_request_id->empty()) {
            input.submission_request_id = status->submission_request_id;
            target_->submission_request_id = status->submission_request_id;
            auto* contents = tab->GetContents();
            const auto* profile = browser_->GetProfile();
            input.review_available =
                !browser_->IsDeleteScheduled() && contents &&
                !contents->IsBeingDestroyed() &&
                !contents->GetController().GetPendingEntry() && profile &&
                profile->IsRegularProfile() && !profile->IsOffTheRecord() &&
                target_->submission_request_id->size() <= 512;
          } else if (snapshot.driver == WheelDriver::kNeedsYou ||
                     (snapshot.driver == WheelDriver::kYou &&
                      input.sign_in_handoff)) {
            target_->pending_item_id =
                automation::LaneObservers::ShownPendingItem(status);
            input.runs_item_available =
                target_->pending_item_id.has_value() &&
                !browser_->IsDeleteScheduled() &&
                runs_notifier_available_.Run();
          }
        }
      }
    }
  } else {
    wheel_watch_.reset();
    live_media_capture_ = {};
    tab_key_.reset();
  }

  auto* page = tab && tab->GetContents()
                   ? tab->GetContents()->GetPrimaryMainFrame()
                   : nullptr;
  input.review_revealed = revealed_review_ && revealed_review_ == target_ &&
                          page && page->IsActive() &&
                          review_document_.AsRenderFrameHostIfValid() == page &&
                          input.review_available && input.window_active &&
                          input.tab_visible && input.control_connected;
  if (!input.review_revealed) {
    revealed_review_.reset();
    review_document_ = {};
  }
  decision_ = DecideWheelStrip(input);
  if (auto* strip = static_cast<WheelStripView*>(strip_.view())) {
    const Profile* profile = browser_ ? browser_->GetProfile() : nullptr;
    strip->SetMotionLevel(
        motion::MotionLevelFor(profile ? profile->GetPrefs() : nullptr));
    const bool current_ear = tab_key_ && tab_key_ == capture_tab_;
    if (ShowsBrowserSharing(live_capture, current_ear, ear_capture_)) {
      strip->SetBands(decision_, u"This tab · Capturing",
                      u"Live audio, camera or screen sharing", true);
      strip->SetCaptureControls(false, {}, {});
    } else if (current_ear) {
      strip->SetBands(decision_, capture_status_, capture_scope_,
                      ear_capture_ == WheelEarCapture::kRecordingAudio);
      strip->SetCaptureControlsWithLabel(
          capture_paused_, capture_toggle_, capture_stop_,
          capture_toggle_label_, capture_stop_label_, capture_open_notes_,
          capture_notes_retry_);
    } else {
      strip->SetBands(decision_, {}, {}, false);
      strip->SetCaptureControls(false, {}, {});
    }
    strip->SetCapturePick(capture_pick_);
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
  if (requested == WheelStripCall::kOpenRuns) {
    if (clicked_target->pending_item_id) {
      open_runs_item_.Run(*clicked_target->pending_item_id);
    }
    return;
  }
  if (requested == WheelStripCall::kReview) {
    auto* tab = browser_->GetActiveTabInterface();
    auto* page = tab && tab->GetContents()
                     ? tab->GetContents()->GetPrimaryMainFrame()
                     : nullptr;
    if (page && page->IsActive()) {
      revealed_review_ = clicked_target;
      review_document_ = page->GetWeakDocumentPtr();
      Refresh();
    }
    return;
  }
  if (requested == WheelStripCall::kOpenReview) {
    revealed_review_.reset();
    review_document_ = {};
    Refresh();
    if (clicked_target->submission_request_id) {
      // Keep the review in the invoking workspace window, using the engine's
      // exact correlation ID. Only the existing Attention surface answers it.
      NavigateParams params(
          browser_,
          GURL("magican://attention?attention_item=" +
               base::EscapeQueryParamValue(
                   *clicked_target->submission_request_id, false)),
          ui::PAGE_TRANSITION_LINK);
      params.disposition = WindowOpenDisposition::kNewForegroundTab;
      Navigate(&params);
    }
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
    const WheelSnapshot current = ReadWheelState(key);
    if (current.driver == WheelDriver::kPeer) {
      auto* active_tab = browser_->GetActiveTabInterface();
      auto* frame = active_tab && active_tab->GetContents()
                        ? active_tab->GetContents()->GetPrimaryMainFrame()
                        : nullptr;
      if (tab_key_ == key && frame && frame->IsActive()) {
        controller->RequestPeerTakeover(key, clicked_target->lane,
                                        clicked_target->execution_id,
                                        frame->GetWeakDocumentPtr());
      }
    } else {
      controller->TakeWheelOnUserInput(key);
      if (controller->HasUserHold(key)) {
        host->HandOffPresentationTab(key);
      }
    }
  } else if (requested == WheelStripCall::kResume) {
    host->RequestExecutionControl(clicked_target->lane,
                                  clicked_target->execution_id, "resume",
                                  clicked_target->tab);
  }
  Refresh();
}

}  // namespace magican::wheel
