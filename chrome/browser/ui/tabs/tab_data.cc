// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/tabs/tab_data.h"

#include <string>

#include "base/check.h"
#include "base/functional/bind.h"
#include "base/memory/scoped_refptr.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "build/build_config.h"
#include "chrome/browser/collaboration/messaging/messaging_backend_service_factory.h"
#include "chrome/browser/magican/wheel/foreign_devtools_state.h"
#include "chrome/browser/ui/performance_controls/tab_resource_usage_tab_helper.h"
#include "chrome/browser/ui/tab_ui_helper.h"
#include "chrome/browser/ui/tabs/alert/tab_alert_controller.h"
#include "chrome/browser/ui/tabs/contents_observing_tab_feature.h"
#include "chrome/browser/ui/tabs/public/tab_features.h"
#include "chrome/browser/ui/tabs/saved_tab_groups/collaboration_messaging_tab_data.h"
#include "chrome/browser/ui/tabs/saved_tab_groups/saved_tab_group_utils.h"
#include "chrome/browser/ui/tabs/tab_change_type.h"
#include "chrome/browser/ui/thumbnails/thumbnail_image.h"
#include "chrome/browser/ui/thumbnails/thumbnail_tab_helper.h"
#include "components/collaboration/public/messaging/messaging_backend_service.h"
#include "components/tabs/public/tab_alert.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/everyday_magic/em_tab_helper.h"
#include "chrome/browser/magican/purposes/tab_purposes.h"
#endif

namespace tabs {

namespace {

std::optional<magican::wheel::TabPurposeLabel> PurposeLabelFor(
    tabs::TabInterface& tab) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  return magican::purposes::PurposeLabelForTab(tab);
#else
  return std::nullopt;
#endif
}

// Whether the Ear is recording tab audio. Page observation does not show REC.
bool EarIsListening(tabs::TabInterface& tab) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  auto* features = tab.GetTabFeatures();
  auto* helper = features ? features->magican_em_tab_helper() : nullptr;
  return helper && helper->IsTabAudioRecording();
#else
  return false;
#endif
}

// Runs `cb` whenever the Ear starts, pauses, resumes or stops on this tab. A
// tab with no helper is never observed.
base::CallbackListSubscription ObserveEar(tabs::TabInterface& tab,
                                          base::RepeatingClosure cb) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  auto* features = tab.GetTabFeatures();
  auto* helper = features ? features->magican_em_tab_helper() : nullptr;
  return helper ? helper->ObserveListening(std::move(cb))
                : base::CallbackListSubscription();
#else
  return base::CallbackListSubscription();
#endif
}

}  // namespace

TabData TabData::FromTabInterface(tabs::TabInterface* tab_interface) {
  TabUIHelper* const tab_ui_helper = TabUIHelper::From(tab_interface);
  tabs::TabAlertController* const tab_alert_controller =
      tabs::TabAlertController::From(tab_interface);

  TabData tab_data;
  tab_data.title = tab_ui_helper->GetTitle();
  tab_data.should_render_loading_title =
      tab_ui_helper->ShouldRenderLoadingTitle();
  tab_data.should_themify_favicon = tab_ui_helper->ShouldThemifyFavicon();
  tab_data.should_display_favicon =
      tab_interface->IsPinned() || tab_ui_helper->ShouldDisplayFavicon();
  tab_data.is_monochrome_favicon = tab_ui_helper->IsMonochromeFavicon();
  tab_data.favicon = tab_ui_helper->GetFavicon();
  tab_data.should_hide_throbber = tab_ui_helper->ShouldHideThrobber();
  tab_data.is_crashed = tab_ui_helper->IsCrashed();
  tab_data.should_display_url = tab_ui_helper->ShouldDisplayURL();
  tab_data.visible_url = tab_ui_helper->GetVisibleURL();
  tab_data.needs_attention = tab_ui_helper->needs_attention();
  tab_data.should_show_discard_status =
      tab_ui_helper->ShouldShowDiscardStatus();
  tab_data.discarded_memory_savings =
      tab_ui_helper->GetDiscardedMemorySavings();
  tab_data.network_state = tab_ui_helper->GetTabNetworkState();
  tab_data.is_tab_discarded = tab_ui_helper->IsDiscarded();
  tab_data.last_committed_url = tab_ui_helper->GetLastCommittedURL();
  tab_data.alert_state = tab_alert_controller->GetAlertToShow();
  const auto wheel_state =
      magican::wheel::ReadWheelState(tab_interface->GetHandle().raw_value());
  tab_data.wheel_driver = wheel_state.driver;
  tab_data.wheel_tutor = wheel_state.tutor;
  tab_data.wheel_peer_name = base::UTF8ToUTF16(wheel_state.peer_name);
  if (magican::wheel::IsWheelUiEnabled()) {
    using magican::wheel::ForeignDevToolsState;
    auto* state =
        ForeignDevToolsState::FromWebContents(tab_interface->GetContents());
    tab_data.has_foreign_devtools = state && state->attached();
  }
  tab_data.live_media_capture = tab_alert_controller->HasLiveMediaCapture();
  tab_data.ear_listening = EarIsListening(*tab_interface);
  tab_data.purpose_label = PurposeLabelFor(*tab_interface);
  tab_data.pinned = tab_interface->IsPinned();
  tab_data.blocked = tab_interface->IsBlocked();

  ThumbnailTabHelper* const thumbnail_tab_helper =
      ThumbnailTabHelper::From(tab_interface);
  tab_data.thumbnail =
      thumbnail_tab_helper ? thumbnail_tab_helper->thumbnail() : nullptr;

  TabResourceUsageTabHelper* const tab_resource_usage_tab_helper =
      TabResourceUsageTabHelper::From(tab_interface);
  tab_data.tab_resource_usage = tab_resource_usage_tab_helper->resource_usage();

  tab_groups::CollaborationMessagingTabData* collaboration_messaging =
      tab_groups::CollaborationMessagingTabData::From(tab_interface);
  tab_data.collaboration_messaging =
      collaboration_messaging ? collaboration_messaging->GetWeakPtr() : nullptr;

  return tab_data;
}

TabData::TabData() = default;
TabData::TabData(const TabData& other) = default;
TabData::TabData(TabData&& other) = default;
TabData::~TabData() = default;
TabData& TabData::operator=(const TabData& other) = default;
TabData& TabData::operator=(TabData&& other) = default;

bool TabData::operator==(const TabData& other) const {
  return title == other.title &&
         should_render_loading_title == other.should_render_loading_title &&
         should_themify_favicon == other.should_themify_favicon &&
         should_display_favicon == other.should_display_favicon &&
         is_monochrome_favicon == other.is_monochrome_favicon &&
         favicon == other.favicon &&
         should_hide_throbber == other.should_hide_throbber &&
         is_crashed == other.is_crashed &&
         should_display_url == other.should_display_url &&
         visible_url == other.visible_url &&
         needs_attention == other.needs_attention &&
         should_show_discard_status == other.should_show_discard_status &&
         discarded_memory_savings == other.discarded_memory_savings &&
         network_state == other.network_state &&
         is_tab_discarded == other.is_tab_discarded &&
         last_committed_url == other.last_committed_url &&
         alert_state == other.alert_state &&
         wheel_driver == other.wheel_driver &&
         wheel_tutor == other.wheel_tutor &&
         wheel_peer_name == other.wheel_peer_name &&
         purpose_label == other.purpose_label &&
         has_foreign_devtools == other.has_foreign_devtools &&
         live_media_capture == other.live_media_capture &&
         ear_listening == other.ear_listening &&
         pinned == other.pinned && blocked == other.blocked &&
         thumbnail == other.thumbnail &&
         tab_resource_usage == other.tab_resource_usage;
}

TabDataObserver::TabDataObserver(TabInterface* tab_interface)
    : tab_interface_(tab_interface) {
  CHECK(tab_interface_);
  TabUIHelper* const tab_ui_helper = TabUIHelper::From(tab_interface);
  tab_ui_change_subscription_ =
      tab_ui_helper->AddTabUIChangeCallback(base::BindRepeating(
          &TabDataObserver::OnTabUIChange, base::Unretained(this)));
  tabs::TabAlertController* const tab_alert_controller =
      tabs::TabAlertController::From(tab_interface);
  alert_change_subscription_ =
      tab_alert_controller->AddAlertToShowChangedCallback(base::BindRepeating(
          &TabDataObserver::OnAlertsChanged, base::Unretained(this)));
  pinned_state_change_subscription_ =
      tab_interface_->RegisterPinnedStateChanged(base::BindRepeating(
          &TabDataObserver::OnPinnedStateChanged, base::Unretained(this)));
  blocked_state_change_subscription_ =
      tab_interface_->RegisterBlockedStateChanged(base::BindRepeating(
          &TabDataObserver::OnBlockedStateChanged, base::Unretained(this)));
  tab_discarded_subscription_ =
      tab_interface_->RegisterWillDiscardContents(base::BindRepeating(
          &TabDataObserver::OnTabDiscarded, base::Unretained(this)));
  tab_detached_subscription_ =
      tab_interface_->RegisterWillDetach(base::BindRepeating(
          &TabDataObserver::OnTabDetached, base::Unretained(this)));
  tab_inserted_subscription_ =
      tab_interface_->RegisterDidInsert(base::BindRepeating(
          &TabDataObserver::OnTabInserted, base::Unretained(this)));
  TabResourceUsageTabHelper* const tab_resource_usage_tab_helper =
      TabResourceUsageTabHelper::From(tab_interface_);
  tab_resource_usage_subscription_ =
      tab_resource_usage_tab_helper->AddResourceUsageChangeCallback(
          base::BindRepeating(&TabDataObserver::OnResourceUsageChanged,
                              base::Unretained(this)));

  if (magican::wheel::IsWheelUiEnabled()) {
    wheel_observation_ =
        std::make_unique<magican::wheel::WheelStateObservation>(
            tab_interface->GetHandle().raw_value(),
            base::BindRepeating(&TabDataObserver::OnWheelChanged,
                                base::Unretained(this)));
    ObserveForeignDevTools(tab_interface->GetContents());
  }
  live_media_capture_subscription_ =
      tab_alert_controller->ObserveLiveMediaCapture(base::BindRepeating(
          &TabDataObserver::OnLiveMediaCaptureChanged, base::Unretained(this)));
  ear_listening_subscription_ = ObserveEar(
      *tab_interface,
      base::BindRepeating(&TabDataObserver::OnEarListeningChanged,
                          base::Unretained(this)));
  group_changed_subscription_ =
      tab_interface_->RegisterGroupChanged(base::BindRepeating(
          &TabDataObserver::OnGroupChanged, base::Unretained(this)));
  split_changed_subscription_ =
      tab_interface_->RegisterSplitChanged(base::BindRepeating(
          &TabDataObserver::UpdatePurposeLabelSoon, base::Unretained(this)));
  ownership_changed_subscription_ =
      tab_interface_->RegisterMagicanOwnershipChanged(base::BindRepeating(
          &TabDataObserver::UpdatePurposeLabelSoon, base::Unretained(this)));
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  teach_stage_purpose_subscription_ =
      magican::purposes::ObserveTeachStagePurpose(base::BindRepeating(
          [](TabDataObserver* self, content::WebContents& changed) {
            if (self->tab_interface_ &&
                self->tab_interface_->GetContents() == &changed) {
              self->UpdatePurposeLabel();
            }
          },
          base::Unretained(this)));
#endif
  // Initialize the tab data.
  OnTabUIChange();
}

TabDataObserver::~TabDataObserver() = default;

base::CallbackListSubscription TabDataObserver::RegisterTabDataChangedCallback(
    base::RepeatingCallback<void(TabChangeType, const TabData&)> callback) {
  return tab_data_changed_callback_list_.Add(std::move(callback));
}

void TabDataObserver::NotifyTabDataChanged(TabChangeType change_type) {
  tab_data_changed_callback_list_.Notify(change_type, tab_data_);
}

void TabDataObserver::OnTabUIChange() {
  TabData updated_tab_data = TabData::FromTabInterface(tab_interface_);
  if (tab_data_ != updated_tab_data) {
    const TabChangeType change_type =
        tab_data_.needs_attention != updated_tab_data.needs_attention &&
                tab_data_.wheel_driver == updated_tab_data.wheel_driver &&
                tab_data_.purpose_label == updated_tab_data.purpose_label &&
                tab_data_.has_foreign_devtools ==
                    updated_tab_data.has_foreign_devtools &&
                tab_data_.live_media_capture ==
                    updated_tab_data.live_media_capture &&
                tab_data_.ear_listening == updated_tab_data.ear_listening
            ? TabChangeType::kAttentionOnly
            : TabChangeType::kAll;
    tab_data_ = updated_tab_data;
    NotifyTabDataChanged(change_type);
  }
}

void TabDataObserver::OnAlertsChanged(std::optional<TabAlert> alert_to_show) {
  if (tab_data_.alert_state != alert_to_show) {
    tab_data_.alert_state = alert_to_show;
    NotifyTabDataChanged(TabChangeType::kAll);
  }
}

void TabDataObserver::OnWheelChanged(magican::wheel::WheelSnapshot snapshot) {
  // A presenter publishes its lesson purpose when the native lane takes
  // custody. The same update also removes the label on lane retirement.
  const auto purpose_label =
      tab_interface_ ? PurposeLabelFor(*tab_interface_) : std::nullopt;
  const std::u16string peer_name = base::UTF8ToUTF16(snapshot.peer_name);
  if (tab_data_.wheel_driver != snapshot.driver ||
      tab_data_.wheel_tutor != snapshot.tutor ||
      tab_data_.wheel_peer_name != peer_name ||
      tab_data_.purpose_label != purpose_label) {
    tab_data_.wheel_driver = snapshot.driver;
    tab_data_.wheel_tutor = snapshot.tutor;
    tab_data_.wheel_peer_name = peer_name;
    tab_data_.purpose_label = purpose_label;
    NotifyTabDataChanged(TabChangeType::kAll);
  }
}

void TabDataObserver::ObserveForeignDevTools(content::WebContents* contents) {
  using magican::wheel::ForeignDevToolsState;
  auto* state = ForeignDevToolsState::GetOrCreateForWebContents(contents);
  foreign_devtools_subscription_ = state->RegisterChangedCallback(
      base::BindRepeating(&TabDataObserver::OnForeignDevToolsChanged,
                          base::Unretained(this), base::Unretained(state)));
  tab_data_.has_foreign_devtools = state->attached();
}

void TabDataObserver::OnForeignDevToolsChanged(
    magican::wheel::ForeignDevToolsState* state) {
  if (tab_data_.has_foreign_devtools != state->attached()) {
    tab_data_.has_foreign_devtools = state->attached();
    NotifyTabDataChanged(TabChangeType::kAll);
  }
}

void TabDataObserver::OnLiveMediaCaptureChanged(bool live) {
  if (tab_data_.live_media_capture != live) {
    tab_data_.live_media_capture = live;
    NotifyTabDataChanged(TabChangeType::kAll);
  }
}

void TabDataObserver::OnEarListeningChanged() {
  const bool listening = EarIsListening(*tab_interface_);
  if (tab_data_.ear_listening != listening) {
    tab_data_.ear_listening = listening;
    NotifyTabDataChanged(TabChangeType::kAll);
  }
}

void TabDataObserver::OnGroupChanged(
    tabs::TabInterface* tab_interface,
    std::optional<tab_groups::TabGroupId> new_group) {
  UpdatePurposeLabelSoon();
}

void TabDataObserver::UpdatePurposeLabelSoon() {
  // Tab-strip events can run before the collection or contents is replaced.
  // AssignPurposeToTab also stores the purpose after grouping the tab.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&TabDataObserver::UpdatePurposeLabel,
                                weak_factory_.GetWeakPtr()));
}

void TabDataObserver::UpdatePurposeLabel() {
  if (!tab_interface_) {
    return;
  }
  const auto purpose_label = PurposeLabelFor(*tab_interface_);
  if (tab_data_.purpose_label != purpose_label) {
    tab_data_.purpose_label = purpose_label;
    NotifyTabDataChanged(TabChangeType::kAll);
  }
}

void TabDataObserver::OnPinnedStateChanged(tabs::TabInterface* tab_interface,
                                           bool new_pinned_state) {
  if (tab_data_.pinned != new_pinned_state) {
    tab_data_.pinned = new_pinned_state;
    UpdatePurposeLabelSoon();
    NotifyTabDataChanged(TabChangeType::kAll);
  }
}

void TabDataObserver::OnBlockedStateChanged(tabs::TabInterface* tab_interface,
                                            bool new_blocked_state) {
  if (tab_data_.blocked != new_blocked_state) {
    tab_data_.blocked = new_blocked_state;
    NotifyTabDataChanged(TabChangeType::kAll);
  }
}

void TabDataObserver::OnTabDiscarded(tabs::TabInterface* tab_interface,
                                     content::WebContents* old_web_contents,
                                     content::WebContents* new_web_contents) {
  UpdatePurposeLabelSoon();
  const bool had_foreign_devtools = tab_data_.has_foreign_devtools;
  if (magican::wheel::IsWheelUiEnabled()) {
    ObserveForeignDevTools(new_web_contents);
  }


  // Update the thumbnail because the thumbnail's delegate has changed after a
  // discard. TabFeatures has already recreated the helper for the new
  // contents: it subscribed to the discard callback list first.
  ThumbnailTabHelper* const thumbnail_tab_helper =
      ThumbnailTabHelper::From(tab_interface);
  scoped_refptr<ThumbnailImage> updated_thumbnail =
      thumbnail_tab_helper ? thumbnail_tab_helper->thumbnail() : nullptr;
  if (tab_data_.thumbnail != updated_thumbnail ||
      had_foreign_devtools != tab_data_.has_foreign_devtools) {
    tab_data_.thumbnail = updated_thumbnail;
    NotifyTabDataChanged(TabChangeType::kAll);
  }
}

void TabDataObserver::OnTabDetached(tabs::TabInterface* tab_interface,
                                    tabs::TabInterface::DetachReason reason) {
  if (reason == tabs::TabInterface::DetachReason::kDelete) {
    tab_ui_change_subscription_ = base::CallbackListSubscription();
    alert_change_subscription_ = base::CallbackListSubscription();
    pinned_state_change_subscription_ = base::CallbackListSubscription();
    blocked_state_change_subscription_ = base::CallbackListSubscription();
    tab_detached_subscription_ = base::CallbackListSubscription();
    tab_inserted_subscription_ = {};
    tab_resource_usage_subscription_ = base::CallbackListSubscription();
    wheel_observation_.reset();
    foreign_devtools_subscription_ = {};
    live_media_capture_subscription_ = {};
    ear_listening_subscription_ = {};
    group_changed_subscription_ = {};
    split_changed_subscription_ = {};
    ownership_changed_subscription_ = {};
    teach_stage_purpose_subscription_ = {};
    weak_factory_.InvalidateWeakPtrs();
    tab_interface_ = nullptr;
  } else {
    UpdatePurposeLabelSoon();
  }
}

void TabDataObserver::OnTabInserted(tabs::TabInterface* tab_interface) {
  UpdatePurposeLabelSoon();
}

void TabDataObserver::OnResourceUsageChanged(
    scoped_refptr<const ::TabResourceUsage> usage) {
  tab_data_.tab_resource_usage = usage;
  NotifyTabDataChanged(TabChangeType::kResourceUsageOnly);
}

}  // namespace tabs
