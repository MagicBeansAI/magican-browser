// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/tabs/tab_management.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/i18n/time_formatting.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "chrome/browser/magican/automation/method_policy.h"
#include "chrome/browser/magican/automation/url_policy.h"
#include "chrome/browser/magican/purposes/tab_purposes.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/chrome_switches.h"
#include "components/sessions/core/session_id.h"
#include "components/tab_groups/tab_group_id.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "url/gurl.h"

namespace magican::tabs_ui {

namespace {

using automation::AutomationHost;
using automation::AutomationSession;
using automation::BrowserLevelAction;
using EligibilityResolver =
    base::RepeatingCallback<bool(const content::WebContents&)>;
using Result = base::expected<base::DictValue, std::string>;

constexpr char kUnavailable[] = "tab inventory or selection unavailable";
constexpr base::TimeDelta kSnapshotLifetime = base::Minutes(2);

EligibilityResolver& Resolver() {
  static base::NoDestructor<EligibilityResolver> resolver;
  return *resolver;
}

std::string NewId() {
  return base::Uuid::GenerateRandomV4().AsLowercaseString();
}

const std::string* GetRequestId(const base::DictValue& params) {
  const std::string* id = params.FindString("requestId");
  return id && !id->empty() && id->size() <= 128 ? id : nullptr;
}

bool IsEligibleWindow(BrowserWindowInterface* window, const Profile* profile) {
  return window && window->GetProfile() == profile &&
         window->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
         !window->IsDeleteScheduled() && window->GetTabStripModel() &&
         !window->GetTabStripModel()->closing_all();
}

bool IsEligibleContents(content::WebContents* contents, const Profile* profile) {
  if (!contents || contents->IsBeingDestroyed() ||
      contents->GetBrowserContext() != profile || !Resolver()) {
    return false;
  }
  const GURL ui_origin(
      base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII(
          switches::kMagicanUiOrigin));
  const GURL& url = contents->GetLastCommittedURL();
  return url.is_valid() && !url.SchemeIs("data") &&
         !automation::IsMagicianUiUrl(url, ui_origin) &&
         !automation::IsMagicianUiUrl(contents->GetVisibleURL(), ui_origin) &&
         Resolver().Run(*contents);
}

std::string DisplayUrl(const GURL& url) {
  GURL::Replacements replacements;
  replacements.ClearUsername();
  replacements.ClearPassword();
  return url.ReplaceComponents(replacements).spec();
}

std::string_view PurposeKind(tab_groups::TabGroupPurposeKind kind) {
  switch (kind) {
    case tab_groups::TabGroupPurposeKind::kLoose:
      return "loose";
    case tab_groups::TabGroupPurposeKind::kTask:
      return "task";
    case tab_groups::TabGroupPurposeKind::kThread:
      return "thread";
    case tab_groups::TabGroupPurposeKind::kLesson:
      return "lesson";
  }
}

}  // namespace

struct TabManagement::Snapshot {
  struct Tab {
    base::WeakPtr<content::WebContents> contents;
    tabs::TabHandle handle;
    SessionID window;
    int64_t navigation_id;
    GURL url;
  };

  struct Group {
    SessionID window;
    tab_groups::TabGroupId id;
  };

  Snapshot(Profile& profile, const std::string& request_id)
      : profile(profile.GetWeakPtr()), request_id(request_id) {}

  base::DictValue Inventory();
  Result FindDuplicates(const base::DictValue& params) const;
  tabs::TabInterface* Resolve(const Tab& captured) const;

  const base::WeakPtr<Profile> profile;
  const std::string request_id;
  const std::string id = NewId();
  const base::TimeTicks expires = base::TimeTicks::Now() + kSnapshotLifetime;
  std::map<std::string, SessionID> windows;
  std::map<std::string, Tab> tab_entries;
  std::map<std::string, Group> groups;
};

base::DictValue TabManagement::Snapshot::Inventory() {
  base::ListValue window_values;
  for (BrowserWindowInterface* window : GetAllBrowserWindowInterfaces()) {
    if (!IsEligibleWindow(window, profile.get())) {
      continue;
    }
    const SessionID window_id = window->GetSessionID();
    TabStripModel* strip = window->GetTabStripModel();
    std::map<tab_groups::TabGroupId, std::string> group_ids;
    base::ListValue tab_values;
    for (tabs::TabInterface* tab : window->GetAllTabInterfaces()) {
      content::WebContents* contents = tab ? tab->GetContents() : nullptr;
      if (!IsEligibleContents(contents, profile.get()) ||
          !contents->GetPrimaryMainFrame()) {
        continue;
      }
      const std::string tab_id = NewId();
      const GURL& url = contents->GetLastCommittedURL();
      tab_entries.emplace(
          tab_id, Tab{contents->GetWeakPtr(), tab->GetHandle(), window_id,
                      contents->GetPrimaryMainFrame()->GetNavigationId(), url});
      base::DictValue item;
      item.Set("tabId", tab_id);
      item.Set("title", contents->GetTitle());
      item.Set("url", DisplayUrl(url));
      item.Set("active", strip->GetActiveTab() == tab);
      item.Set("audible", contents->IsCurrentlyAudible());
      item.Set("pinned", tab->IsPinned());
      const base::Time last_active = tab->GetLastActiveTime();
      item.Set("lastActiveAt", last_active.is_null()
                                   ? base::Value()
                                   : base::Value(base::TimeFormatAsIso8601(
                                         last_active)));
      item.Set("group", base::Value());
      if (auto group = tab->GetGroup();
          group && strip->group_model() &&
          strip->group_model()->ContainsTabGroup(*group)) {
        auto [it, inserted] = group_ids.try_emplace(*group);
        if (inserted) {
          it->second = NewId();
          groups.emplace(it->second, Group{window_id, *group});
        }
        base::DictValue metadata;
        metadata.Set("groupId", it->second);
        metadata.Set("title", strip->group_model()
                                  ->GetTabGroup(*group)
                                  ->visual_data()
                                  ->title());
        item.Set("group", std::move(metadata));
      }
      item.Set("purpose", base::Value());
      if (auto purpose = purposes::PurposeForTab(*tab)) {
        base::DictValue metadata;
        metadata.Set("kind", PurposeKind(purpose->kind));
        item.Set("purpose", std::move(metadata));
      }
      tab_values.Append(std::move(item));
    }
    if (!tab_values.empty()) {
      const std::string opaque_window_id = NewId();
      windows.emplace(opaque_window_id, window_id);
      base::DictValue item;
      item.Set("windowId", opaque_window_id);
      item.Set("tabs", std::move(tab_values));
      window_values.Append(std::move(item));
    }
  }

  base::DictValue result;
  result.Set("snapshotId", id);
  result.Set("windows", std::move(window_values));
  return result;
}

tabs::TabInterface* TabManagement::Snapshot::Resolve(
    const Tab& captured) const {
  content::WebContents* contents = captured.contents.get();
  if (!profile || !IsEligibleContents(contents, profile.get()) ||
      !contents->GetPrimaryMainFrame() ||
      contents->GetPrimaryMainFrame()->GetNavigationId() !=
          captured.navigation_id ||
      contents->GetLastCommittedURL() != captured.url) {
    return nullptr;
  }
  tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(contents);
  if (!tab || tab->GetHandle() != captured.handle) {
    return nullptr;
  }
  BrowserWindowInterface* window = tab->GetBrowserWindowInterface();
  if (!IsEligibleWindow(window, profile.get()) ||
      window->GetSessionID() != captured.window ||
      window->GetTabStripModel()->GetIndexOfTab(tab) < 0) {
    return nullptr;
  }
  return tab;
}

Result TabManagement::Snapshot::FindDuplicates(
    const base::DictValue& params) const {
  std::optional<SessionID> window;
  if (params.contains("windowId")) {
    const std::string* id = params.FindString("windowId");
    if (!id) {
      return base::unexpected(kUnavailable);
    }
    auto it = windows.find(*id);
    if (it == windows.end()) {
      return base::unexpected(kUnavailable);
    }
    if (!IsEligibleWindow(
            GlobalBrowserCollection::GetInstance()->FindBrowserWithID(
                it->second),
            profile.get())) {
      return base::unexpected(kUnavailable);
    }
    window = it->second;
  }
  std::map<GURL, base::ListValue> matches;
  for (const auto& [id, captured] : tab_entries) {
    if ((!window || *window == captured.window) && Resolve(captured)) {
      matches[captured.url].Append(id);
    }
  }
  base::ListValue duplicate_groups;
  for (auto& [url, ids] : matches) {
    if (ids.size() > 1) {
      duplicate_groups.Append(std::move(ids));
    }
  }
  base::DictValue result;
  result.Set("groups", std::move(duplicate_groups));
  return result;
}

void SetTabManagementEligibilityResolver(EligibilityResolver resolver) {
  Resolver() = std::move(resolver);
}

TabManagement::TabManagement() = default;
TabManagement::~TabManagement() = default;

void TabManagement::HandleRequest(AutomationSession* session,
                                  Profile* profile,
                                  BrowserLevelAction action,
                                  const base::DictValue& params,
                                  AutomationHost::ControlReply reply) {
  const std::string* request_id = GetRequestId(params);
  if (!profile || !profile->IsRegularProfile() || !request_id || !Resolver()) {
    std::move(reply).Run(base::unexpected(kUnavailable));
    return;
  }
  if (action == BrowserLevelAction::kListTabs) {
    auto snapshot = std::make_unique<Snapshot>(*profile, *request_id);
    auto result = snapshot->Inventory();
    snapshots_.insert_or_assign(session, std::move(snapshot));
    std::move(reply).Run(std::move(result));
    return;
  }
  const std::string* snapshot_id = params.FindString("snapshotId");
  auto it = snapshots_.find(session);
  if (it == snapshots_.end() || !snapshot_id ||
      it->second->profile.get() != profile || it->second->id != *snapshot_id ||
      it->second->request_id != *request_id ||
      base::TimeTicks::Now() >= it->second->expires) {
    std::move(reply).Run(base::unexpected(kUnavailable));
    return;
  }
  std::move(reply).Run(it->second->FindDuplicates(params));
}

void TabManagement::ForgetSession(AutomationSession* session) {
  snapshots_.erase(session);
}

}  // namespace magican::tabs_ui
