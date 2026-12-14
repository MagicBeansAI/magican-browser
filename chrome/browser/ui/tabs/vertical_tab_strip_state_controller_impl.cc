// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/tabs/vertical_tab_strip_state_controller_impl.h"

#include <algorithm>
#include <optional>

#include "base/auto_reset.h"
#include "base/i18n/rtl.h"
#include "base/metrics/user_metrics.h"
#include "base/metrics/user_metrics_action.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/to_string.h"
#include "base/timer/timer.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sessions/session_service.h"
#include "chrome/browser/sessions/session_service_factory.h"
#include "chrome/browser/ui/actions/actions_util.h"
#include "chrome/browser/ui/actions/chrome_action_id.h"
#include "chrome/browser/ui/browser_element_identifiers.h"
#include "chrome/browser/ui/browser_window/public/browser_window_features.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state_controller.h"
#include "chrome/browser/ui/toasts/api/toast_id.h"
#include "chrome/browser/ui/toasts/toast_controller.h"
#include "chrome/browser/ui/user_education/browser_user_education_interface.h"
#include "chrome/browser/ui/views/interaction/browser_elements_views.h"
#include "chrome/common/pref_names.h"
#include "chrome/grit/generated_resources.h"
#include "components/feature_engagement/public/feature_constants.h"
#include "components/prefs/pref_notifier_impl.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/core/session_id.h"
#include "ui/actions/actions.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/ui_base_features.h"
#include "ui/views/vector_icons.h"

namespace tabs {

VerticalTabStripStateControllerImpl::VerticalTabStripStateControllerImpl(
    BrowserWindowInterface& browser_window,
    PrefService* pref_service,
    actions::ActionItem* root_action_item,
    SessionService* session_service,
    SessionID session_id,
    std::optional<bool> restored_state_collapsed,
    std::optional<int> restored_state_uncollapsed_width)
    : VerticalTabStripStateController(browser_window),
      pref_service_(pref_service),
      root_action_item_(root_action_item),
      session_service_(session_service),
      session_id_(session_id),
      browser_window_(browser_window) {
  pref_change_registrar_.Init(pref_service_);

  is_vertical_tabs_enabled_ =
      pref_service_->GetBoolean(prefs::kVerticalTabsEnabled);

  pref_change_registrar_.Add(
      prefs::kVerticalTabsEnabled,
      base::BindRepeating(&VerticalTabStripStateControllerImpl::OnModeChanged,
                          base::Unretained(this)));

  is_expand_on_hover_enabled_ =
      pref_service_->GetBoolean(prefs::kVerticalTabsExpandOnHoverEnabled);

  pref_change_registrar_.Add(
      prefs::kVerticalTabsExpandOnHoverEnabled,
      base::BindRepeating(
          &VerticalTabStripStateControllerImpl::OnExpandOnHoverEnabledChanged,
          base::Unretained(this)));

  if (restored_state_collapsed.has_value()) {
    SetCollapsed(restored_state_collapsed.value());
  }
  if (restored_state_uncollapsed_width.has_value()) {
    SetUncollapsedWidth(restored_state_uncollapsed_width.value());
  }

  UpdateCollapseActionItem();

  // Observe active browser to update most recently used vertical tabs pref
  // accordingly.
  did_become_active_subscription_ =
      browser_window_->RegisterDidBecomeActive(base::BindRepeating(
          &VerticalTabStripStateControllerImpl::OnDidBecomeActive,
          base::Unretained(this)));

  if (session_service_) {
    session_service_->AddObserver(this);

    bool is_browser_ready = false;
    GlobalBrowserCollection::GetInstance()->ForEach(
        [&is_browser_ready, this](BrowserWindowInterface* browser) {
          if (browser->GetSessionID() == session_id_) {
            is_browser_ready = true;
          }
          return !is_browser_ready;
        });

    if (!is_browser_ready) {
      browser_collection_observation_.Observe(
          GlobalBrowserCollection::GetInstance());
    }
  }

  // Wait before attempting to show the expand on hover IPH on startup. This is
  // an anti-pattern and is generally discouraged for snooze promos.
  if (base::SequencedTaskRunner::HasCurrentDefault()) {
    expand_on_hover_iph_collapse_timer_.Start(
        FROM_HERE, base::Minutes(10),
        base::BindOnce(
            &VerticalTabStripStateControllerImpl::MaybeShowExpandOnHoverIPH,
            base::Unretained(this)));
  }
}

VerticalTabStripStateControllerImpl::~VerticalTabStripStateControllerImpl() {
  if (session_service_) {
    session_service_->RemoveObserver(this);
    session_service_ = nullptr;
  }

  // Prevent dangling pointer.
  if (delegate_) {
    delegate_->SetCollapsedStateUpdatedCallback(base::DoNothing());
  }
}

class VerticalTabStripStateControllerImpl::ScopedEnableStateLockImpl
    : public VerticalTabStripStateController::ScopedEnableStateLock {
 public:
  explicit ScopedEnableStateLockImpl(
      VerticalTabStripStateControllerImpl& controller)
      : controller_(controller) {
    controller_->OnLockCreated();
  }

  ~ScopedEnableStateLockImpl() override { controller_->OnLockDestroyed(); }

 private:
  const raw_ref<VerticalTabStripStateControllerImpl> controller_;
};

std::unique_ptr<VerticalTabStripStateControllerImpl::ScopedEnableStateLock>
VerticalTabStripStateControllerImpl::GetEnableStateLock() {
  return std::make_unique<ScopedEnableStateLockImpl>(*this);
}

void VerticalTabStripStateControllerImpl::SetDelegate(Delegate* delegate) {
  delegate_ = delegate;
  if (delegate_) {
    delegate_->SetCollapsedStateUpdatedCallback(
        base::BindRepeating(&VerticalTabStripStateControllerImpl::SetCollapsed,
                            base::Unretained(this)));
  }
}

bool VerticalTabStripStateControllerImpl::ShouldDisplayVerticalTabs() const {
  return is_vertical_tabs_enabled_;
}

void VerticalTabStripStateControllerImpl::SetVerticalTabsEnabled(bool enabled) {
  // If the user already has a pending mode switch, but tries to change tab
  // strip mode again, ensure the toast is displayed.
  if (enable_state_lock_count_ > 0 && enabled != is_vertical_tabs_enabled_ &&
      pref_service_->GetBoolean(prefs::kVerticalTabsEnabled) == enabled) {
    MaybeShowDelayedToast(enabled);
    return;
  }
  NotifyModeWillChange();
  pref_service_->SetBoolean(prefs::kVerticalTabsEnabled, enabled);
}

bool VerticalTabStripStateControllerImpl::IsCollapsed() const {
  return state_.collapsed;
}

VerticalTabStripCollapseState
VerticalTabStripStateControllerImpl::GetCollapseState() const {
  if (IsCollapsed()) {
    return VerticalTabStripCollapseState::kCollapsed;
  }
  if (delegate_ && delegate_->IsCollapsing()) {
    return VerticalTabStripCollapseState::kCollapsing;
  }
  return VerticalTabStripCollapseState::kExpanded;
}

void VerticalTabStripStateControllerImpl::RequestCollapse(bool collapse) {
  if (!delegate_ ||
      (!collapse &&
       GetCollapseState() != VerticalTabStripCollapseState::kExpanded &&
       GetCompanionRailPinWidthShortfall() > 0)) {
    return;
  }

  if (collapse_request_callback_) {
    preferred_collapsed_ = collapse;
    base::AutoReset<bool> handling(&handling_collapse_request_, true);
    collapse_request_callback_.Run(collapse);
  }
  ApplyCollapseRequest(collapse || companion_rail_collapsed_);
  if (preferred_collapsed_.has_value()) {
    UpdateSessionService();
    UpdatePrefService();
  }

  // Wait a short duration before attempting to show the expand on hover IPH
  // after collapsing.
  if (base::SequencedTaskRunner::HasCurrentDefault()) {
    expand_on_hover_iph_startup_timer_.Start(
        FROM_HERE, base::Seconds(3),
        base::BindOnce(
            &VerticalTabStripStateControllerImpl::MaybeShowExpandOnHoverIPH,
            base::Unretained(this)));
  }
}

void VerticalTabStripStateControllerImpl::SetCollapseRequestCallback(
    CollapseRequestCallback callback) {
  collapse_request_callback_ = std::move(callback);
  if (collapse_request_callback_ && !preferred_collapsed_.has_value()) {
    preferred_collapsed_ =
        state_.collapsed || (delegate_ && delegate_->IsCollapsing());
  }
}

void VerticalTabStripStateControllerImpl::SetCompanionRailCollapsed(
    bool collapsed) {
  if (companion_rail_collapsed_ == collapsed &&
      (!collapsed ||
       GetCollapseState() != VerticalTabStripCollapseState::kExpanded)) {
    return;
  }
  // An unchanged companion request can still need applying after the native
  // view initializes or restores an expanded state. A collapse in flight
  // already owns the transition.
  companion_rail_collapsed_ = collapsed;
  if (!handling_collapse_request_) {
    ApplyCollapseRequest(collapsed || GetPreferredCollapsed());
  }
}

void VerticalTabStripStateControllerImpl::SetCompanionRailPinWidthShortfall(
    int shortfall) {
  if (companion_rail_pin_width_shortfall_ != shortfall) {
    companion_rail_pin_width_shortfall_ = shortfall;
    UpdateCollapseActionItem();
  }
}

int VerticalTabStripStateControllerImpl::GetCompanionRailPinWidthShortfall()
    const {
  return companion_rail_pin_width_shortfall_;
}

void VerticalTabStripStateControllerImpl::SetCompanionRailMaxWidth(
    int max_width) {
  companion_rail_max_width_ = std::max(0, max_width);
}

bool VerticalTabStripStateControllerImpl::GetPreferredCollapsed() const {
  return preferred_collapsed_.value_or(state_.collapsed);
}

void VerticalTabStripStateControllerImpl::ApplyCollapseRequest(bool collapse) {
  if (!delegate_) {
    return;
  }
  delegate_->RequestCollapse(collapse);
  if (preferred_collapsed_.has_value() && !ShouldDisplayVerticalTabs()) {
    // The region remembers its target but has no view to animate.
    SetCollapsed(collapse);
  } else if (delegate_->IsCollapsing()) {
    NotifyCollapseChanged();
  }
}

int VerticalTabStripStateControllerImpl::GetUncollapsedWidth() const {
  return state_.uncollapsed_width;
}

void VerticalTabStripStateControllerImpl::SetUncollapsedWidth(int width) {
  if (state_.uncollapsed_width != width) {
    state_.uncollapsed_width = width;
    NotifyCollapseChanged();
  }
}

bool VerticalTabStripStateControllerImpl::IsExpandOnHoverEnabled() const {
  return is_expand_on_hover_enabled_;
}

void VerticalTabStripStateControllerImpl::SetExpandOnHoverEnabled(
    bool enabled) {
  pref_service_->SetBoolean(prefs::kVerticalTabsExpandOnHoverEnabled, enabled);
}

bool VerticalTabStripStateControllerImpl::IsResizing() const {
  return is_resizing_;
}

void VerticalTabStripStateControllerImpl::SetIsResizing(bool is_resizing) {
  if (is_resizing_ == is_resizing) {
    return;
  }
  is_resizing_ = is_resizing;
  NotifyResizingChanged(is_resizing_);
}

const VerticalTabStripState& VerticalTabStripStateControllerImpl::GetState()
    const {
  return state_;
}

void VerticalTabStripStateControllerImpl::NotifyCollapseChanged() {
  VerticalTabStripStateController::NotifyCollapseChanged(GetCollapseState());
  UpdateCollapseActionItem();
  UpdateSessionService();
  UpdatePrefService();
}

void VerticalTabStripStateControllerImpl::OnModeChanged() {
  const bool new_enabled =
      pref_service_->GetBoolean(prefs::kVerticalTabsEnabled);
  if (new_enabled &&
      !pref_service_->GetBoolean(prefs::kVerticalTabsEnabledFirstTime)) {
    base::RecordAction(
        base::UserMetricsAction("VerticalTabs_EnabledFirstTime"));
    pref_service_->SetBoolean(prefs::kVerticalTabsEnabledFirstTime, true);
  }
  if (enable_state_lock_count_ > 0) {
    if (new_enabled != is_vertical_tabs_enabled_) {
      MaybeShowDelayedToast(new_enabled);
    }
    return;
  }

  is_vertical_tabs_enabled_ = new_enabled;

  NotifyModeChanged();
  UpdateCollapseActionItem();
}

void VerticalTabStripStateControllerImpl::OnExpandOnHoverEnabledChanged() {
  is_expand_on_hover_enabled_ =
      pref_service_->GetBoolean(prefs::kVerticalTabsExpandOnHoverEnabled);
  if (is_expand_on_hover_enabled_) {
    base::RecordAction(
        base::UserMetricsAction("VerticalTabs_ExpandOnHover_Enabled"));
  } else {
    base::RecordAction(
        base::UserMetricsAction("VerticalTabs_ExpandOnHover_Disabled"));
  }
  NotifyExpandOnHoverEnabledChanged(is_expand_on_hover_enabled_);
}

void VerticalTabStripStateControllerImpl::SetCollapsed(bool collapsed) {
  if (state_.collapsed != collapsed) {
    state_.collapsed = collapsed;
    NotifyCollapseChanged();
    if (auto* browser_element_views =
            BrowserElementsViews::From(&*browser_window_);
        collapsed && browser_element_views) {
      browser_element_views->NotifyEvent(
          kTabStripRegionElementId, kVerticalTabStripCollapsedCustomEventId);
    }
  }
}

void VerticalTabStripStateControllerImpl::OnLockCreated() {
  enable_state_lock_count_++;
}

void VerticalTabStripStateControllerImpl::OnLockDestroyed() {
  CHECK_GT(enable_state_lock_count_, 0);
  enable_state_lock_count_--;

  if (enable_state_lock_count_ == 0) {
    bool new_state = pref_service_->GetBoolean(prefs::kVerticalTabsEnabled);
    if (new_state != is_vertical_tabs_enabled_) {
      is_vertical_tabs_enabled_ = new_state;
      NotifyModeChanged();
      UpdateCollapseActionItem();
    }
  }
}

void VerticalTabStripStateControllerImpl::UpdateSessionService() {
  if (session_service_ && !browser_collection_observation_.IsObserving()) {
    session_service_->AddWindowExtraData(
        session_id_, kCollapsedKey, base::ToString(GetPreferredCollapsed()));
    session_service_->AddWindowExtraData(
        session_id_, kUncollapsedWidthKey,
        base::NumberToString(state_.uncollapsed_width));
  }
}

void VerticalTabStripStateControllerImpl::UpdatePrefService() {
  if (pref_service_) {
    pref_service_->SetBoolean(prefs::kVerticalTabsCollapsedState,
                              GetPreferredCollapsed());
    pref_service_->SetInteger(prefs::kVerticalTabsUncollapsedWidth,
                              state_.uncollapsed_width);
  }
}

void VerticalTabStripStateControllerImpl::UpdateCollapseActionItem() {
  const bool is_collapsed =
      GetCollapseState() != VerticalTabStripCollapseState::kExpanded;

  const gfx::VectorIcon& icon = (is_collapsed == base::i18n::IsRTL())
                                    ? features::IsRoundedIconsEnabled()
                                          ? views::kMenuOpenIcon
                                          : views::kMenuOpenOldIcon
                                    : views::kMenuCloseCustomIcon;

  const auto& text =
      is_collapsed ? IDS_EXPAND_VERTICAL_TABS : IDS_COLLAPSE_VERTICAL_TABS;

  const int tooltip_id = is_collapsed ? IDS_EXPAND_VERTICAL_TABS_TOOLTIP
                                      : IDS_COLLAPSE_VERTICAL_TABS_TOOLTIP;

  actions::ActionItem* collapse_action =
      actions::ActionManager::Get().FindAction(kActionToggleCollapseVertical,
                                               root_action_item_);
  if (collapse_action) {
    collapse_action->SetImage(
        ui::ImageModel::FromVectorIcon(icon, ui::kColorIcon));
    collapse_action->SetText(
        chrome::GetCleanText(l10n_util::GetStringUTF16(text)));

    ui::Accelerator accelerator = collapse_action->GetAccelerator();
    const std::u16string shortcut_text = accelerator.GetShortcutText();
    const std::u16string tooltip_text =
        shortcut_text.empty()
            ? chrome::GetCleanText(l10n_util::GetStringUTF16(text))
            : chrome::GetCleanText(
                  l10n_util::GetStringFUTF16(tooltip_id, shortcut_text));
    const bool pin_blocked =
        is_collapsed && GetCompanionRailPinWidthShortfall() > 0;
    collapse_action->SetTooltipText(
        pin_blocked
            ? l10n_util::GetStringFUTF16(
                  IDS_MAGICAN_PANEL_PIN_WIDTH_SHORTFALL,
                  base::NumberToString16(GetCompanionRailPinWidthShortfall()))
            : tooltip_text);
    collapse_action->SetEnabled(ShouldDisplayVerticalTabs() && !pin_blocked);
  }
}

void VerticalTabStripStateControllerImpl::OnDidBecomeActive(
    BrowserWindowInterface* browser) {
  UpdatePrefService();
}

void VerticalTabStripStateControllerImpl::OnDestroying(
    SessionServiceBase* service) {
  if (service == session_service_) {
    session_service_->RemoveObserver(this);
    session_service_ = nullptr;
  }
}

void VerticalTabStripStateControllerImpl::OnBrowserCreated(
    BrowserWindowInterface* browser) {
  if (browser == &*browser_window_) {
    browser_collection_observation_.Reset();
    UpdateSessionService();
    UpdatePrefService();
  }
}

void VerticalTabStripStateControllerImpl::MaybeShowExpandOnHoverIPH() {
  if (ShouldDisplayVerticalTabs() &&
      GetCollapseState() != VerticalTabStripCollapseState::kExpanded &&
      pref_service_->FindPreference(prefs::kVerticalTabsExpandOnHoverEnabled)
          ->IsDefaultValue()) {
    BrowserUserEducationInterface::From(&*browser_window_)
        ->MaybeShowFeaturePromo(
            feature_engagement::kIPHVerticalTabsExpandOnHoverFeature);
  }
}

void VerticalTabStripStateControllerImpl::MaybeShowDelayedToast(
    bool new_enabled) {
  ToastController* const toast_controller =
      ToastController::From(&*browser_window_);
  if (toast_controller) {
    toast_controller->MaybeShowToast(
        ToastParams(new_enabled ? ToastId::kTabStripSwitchDelayedVertical
                                : ToastId::kTabStripSwitchDelayedHorizontal));
  }
}

}  // namespace tabs
