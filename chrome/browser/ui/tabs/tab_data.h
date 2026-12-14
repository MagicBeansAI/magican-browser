// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_TABS_TAB_DATA_H_
#define CHROME_BROWSER_UI_TABS_TAB_DATA_H_

#include <memory>
#include <string>

#include "base/byte_size.h"
#include "base/callback_list.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/observer_list.h"
#include "chrome/browser/magican/wheel/wheel_state.h"
#include "chrome/browser/ui/tabs/contents_observing_tab_feature.h"
#include "chrome/browser/ui/tabs/tab_change_type.h"
#include "components/tabs/public/tab_alert.h"
#include "components/tabs/public/tab_network_state.h"
#include "ui/base/models/image_model.h"
#include "url/gurl.h"

class TabResourceUsage;
class ThumbnailImage;

namespace content {
class WebContents;
}

namespace magican::wheel {
class ForeignDevToolsState;
}

namespace tab_groups {
class CollaborationMessagingTabData;
}  // namespace tab_groups

namespace tabs {
class TabInterface;

struct TabData {
  static TabData FromTabInterface(tabs::TabInterface* tab);

  TabData();
  TabData(const TabData& other);
  TabData(TabData&& other);
  ~TabData();
  TabData& operator=(const TabData& other);
  TabData& operator=(TabData&& other);

  bool operator==(const TabData& other) const;

  // TabUIHelper properties:
  std::u16string title;
  bool should_render_loading_title = false;
  bool should_themify_favicon = false;
  bool should_display_favicon = true;
  bool is_monochrome_favicon = false;
  ui::ImageModel favicon;
  bool should_hide_throbber = false;
  bool is_crashed = false;
  bool should_display_url = true;
  GURL visible_url;
  bool needs_attention = false;
  bool should_show_discard_status = false;
  std::optional<base::ByteSize> discarded_memory_savings;
  TabNetworkState network_state = TabNetworkState::kNone;
  bool is_tab_discarded = false;
  GURL last_committed_url;

  // Alert properties:
  std::optional<TabAlert> alert_state;
  std::optional<magican::wheel::WheelDriver> wheel_driver;
  bool wheel_tutor = false;
  // The peer's name while wheel_driver is kPeer: the chip paints it in place
  // of the static Peer label so the owner sees who drives.
  std::u16string wheel_peer_name;
  // Teach or Thread on a Magican tab with that purpose. The vertical
  // row's chip names it; the horizontal strip keeps only Needs you.
  std::optional<magican::wheel::TabPurposeLabel> purpose_label;
  bool has_foreign_devtools = false;
  bool live_media_capture = false;
  // The Ear is recording this tab's audio. Paused audio and page observation
  // do not show the tab's REC chip or capture mark.
  bool ear_listening = false;

  // TabInterface properties:
  bool pinned = false;
  bool blocked = false;

  scoped_refptr<ThumbnailImage> thumbnail;
  scoped_refptr<const TabResourceUsage> tab_resource_usage;
  base::WeakPtr<tab_groups::CollaborationMessagingTabData>
      collaboration_messaging = nullptr;

  // Something is capturing this tab for the person to see: its own live media,
  // or the Ear listening on it. The tab's REC chip and capture mark read this.
  bool ShowsRec() const { return live_media_capture || ear_listening; }
};

// Caches various data about a tab and notifies subscribers when any of the
// data property updates.
class TabDataObserver {
 public:
  explicit TabDataObserver(tabs::TabInterface* tab_interface);
  ~TabDataObserver();

  base::CallbackListSubscription RegisterTabDataChangedCallback(
      base::RepeatingCallback<void(TabChangeType, const TabData&)> callback);

  const TabData& tab_data() { return tab_data_; }

 private:
  void NotifyTabDataChanged(TabChangeType change_type);
  void OnTabUIChange();
  void OnAlertsChanged(std::optional<TabAlert> alert_to_show);
  void OnWheelChanged(magican::wheel::WheelSnapshot snapshot);
  void ObserveForeignDevTools(content::WebContents* contents);
  void OnForeignDevToolsChanged(magican::wheel::ForeignDevToolsState* state);
  void OnLiveMediaCaptureChanged(bool live);
  // The Ear started, paused, resumed or stopped on this tab.
  void OnEarListeningChanged();
  void OnGroupChanged(tabs::TabInterface* tab_interface,
                      std::optional<tab_groups::TabGroupId> new_group);
  // Read after tab model changes and the current contents have settled.
  void UpdatePurposeLabelSoon();
  void UpdatePurposeLabel();
  void OnPinnedStateChanged(tabs::TabInterface* tab_interface,
                            bool new_pinned_state);
  void OnBlockedStateChanged(tabs::TabInterface* tab_interface,
                             bool new_blocked_state);
  void OnTabDiscarded(tabs::TabInterface* tab_interface,
                      content::WebContents* old_web_contents,
                      content::WebContents* new_web_contents);
  void OnTabDetached(tabs::TabInterface* tab_interface,
                     tabs::TabInterface::DetachReason reason);
  void OnTabInserted(tabs::TabInterface* tab_interface);
  void OnResourceUsageChanged(scoped_refptr<const ::TabResourceUsage> usage);

  TabData tab_data_;

  raw_ptr<tabs::TabInterface> tab_interface_;
  base::CallbackListSubscription tab_ui_change_subscription_;
  base::CallbackListSubscription alert_change_subscription_;
  base::CallbackListSubscription pinned_state_change_subscription_;
  base::CallbackListSubscription blocked_state_change_subscription_;
  base::CallbackListSubscription tab_discarded_subscription_;
  base::CallbackListSubscription tab_detached_subscription_;
  base::CallbackListSubscription tab_inserted_subscription_;
  base::CallbackListSubscription tab_resource_usage_subscription_;
  base::RepeatingCallbackList<void(TabChangeType, const TabData&)>
      tab_data_changed_callback_list_;
  std::unique_ptr<magican::wheel::WheelStateObservation> wheel_observation_;
  base::CallbackListSubscription foreign_devtools_subscription_;
  base::CallbackListSubscription live_media_capture_subscription_;
  base::CallbackListSubscription ear_listening_subscription_;
  base::CallbackListSubscription group_changed_subscription_;
  base::CallbackListSubscription split_changed_subscription_;
  base::CallbackListSubscription ownership_changed_subscription_;
  base::CallbackListSubscription teach_stage_purpose_subscription_;
  base::WeakPtrFactory<TabDataObserver> weak_factory_{this};
};

}  // namespace tabs

#endif  // CHROME_BROWSER_UI_TABS_TAB_DATA_H_
