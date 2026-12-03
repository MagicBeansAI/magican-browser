// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/tabs/tab_management.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/i18n/time_formatting.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "chrome/browser/bookmarks/bookmark_model_factory.h"
#include "chrome/browser/magican/automation/group_color.h"
#include "chrome/browser/magican/automation/method_policy.h"
#include "chrome/browser/magican/automation/url_policy.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/purposes/tab_purposes.h"
#include "chrome/browser/magican/tabs/tab_management_close.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sessions/tab_restore_service_factory.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_tab_strip_model_delegate.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/toasts/api/toast_id.h"
#include "chrome/browser/ui/toasts/toast_controller.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/grit/generated_resources.h"
#include "components/bookmarks/browser/bookmark_model.h"
#include "components/bookmarks/browser/bookmark_utils.h"
#include "components/sessions/core/session_id.h"
#include "components/sessions/core/tab_restore_service_helper.h"
#include "components/tab_groups/tab_group_id.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/url_constants.h"
#include "ui/base/base_window.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/gfx/text_elider.h"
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
constexpr size_t kMaximumSelection = 32;
constexpr size_t kMaximumCloseSelection =
    sessions::TabRestoreServiceHelper::kMaxEntries;
constexpr size_t kMaximumPreviewLength = 200;
constexpr size_t kMaximumConsumedIntents = 65536;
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
         !window->IsDeleteScheduled() && window->GetWindow() &&
         window->GetTabStripModel() &&
         !window->GetTabStripModel()->closing_all();
}

bool IsEligibleContents(content::WebContents* contents,
                        const Profile* profile) {
  if (!contents || contents->IsBeingDestroyed() || magican::NoAiTab(contents) ||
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

GURL UrlWithoutCredentials(const GURL& url) {
  GURL::Replacements replacements;
  replacements.ClearUsername();
  replacements.ClearPassword();
  return url.ReplaceComponents(replacements);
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

struct TabManagement::Snapshot : public base::RefCounted<Snapshot> {
  struct Tab {
    base::WeakPtr<content::WebContents> contents;
    tabs::TabHandle handle;
    SessionID window;
    int64_t navigation_id;
    GURL url;
    std::optional<tab_groups::TabGroupId> group;
    std::optional<split_tabs::SplitTabId> split;
    bool pinned;
  };

  struct Group {
    SessionID window;
    tab_groups::TabGroupId id;
  };

  struct Selected {
    std::string id;
    raw_ptr<const Tab> captured;
  };

  Snapshot(Profile& profile, const std::string& request_id)
      : profile(profile.GetWeakPtr()), request_id(request_id) {}

  base::DictValue Inventory();
  Result FindDuplicates(const base::DictValue& params) const;
  tabs::TabInterface* Resolve(const Tab& captured) const;
  tabs::TabInterface* ResolveForMutation(const Tab& captured,
                                         bool require_layout = true) const;
  std::vector<Selected> Select(BrowserLevelAction action,
                               const base::DictValue& params) const;
  bool CanChangeCollections(tabs::TabInterface& tab,
                            const std::vector<Selected>& selection,
                            bool require_full_group) const;
  tabs::TabInterface* ResolveForClose(
      const Selected& item,
      const std::vector<Selected>& selection) const;
  tabs::TabInterface* ResolveUndoableClose(
      const Selected& item,
      const std::vector<Selected>& selection) const;
  BrowserWindowInterface* FindUndoWindow(SessionID anchor,
                                         const std::vector<Selected>& selection,
                                         bool before_close) const;
  Result Apply(BrowserLevelAction action,
               const base::DictValue& params,
               const std::vector<Selected>& selection) const;

  const base::WeakPtr<Profile> profile;
  const std::string request_id;
  const std::string snapshot_id = NewId();
  const base::TimeTicks expires = base::TimeTicks::Now() + kSnapshotLifetime;
  std::map<std::string, SessionID> windows;
  std::map<std::string, Tab> tab_entries;
  std::map<std::string, Group> groups;

 private:
  friend class base::RefCounted<Snapshot>;
  ~Snapshot() = default;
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
                      contents->GetPrimaryMainFrame()->GetNavigationId(), url,
                      tab->GetGroup(), tab->GetSplit(), tab->IsPinned()});
      base::DictValue item;
      item.Set("tabId", tab_id);
      item.Set("title", contents->GetTitle());
      item.Set("url", UrlWithoutCredentials(url).spec());
      item.Set("active", strip->GetActiveTab() == tab);
      item.Set("audible", contents->IsCurrentlyAudible());
      item.Set("pinned", tab->IsPinned());
      const base::Time last_active = tab->GetLastActiveTime();
      item.Set("lastActiveAt",
               last_active.is_null()
                   ? base::Value()
                   : base::Value(base::TimeFormatAsIso8601(last_active)));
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
        metadata.Set(
            "title",
            strip->group_model()->GetTabGroup(*group)->visual_data()->title());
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
  result.Set("snapshotId", snapshot_id);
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

tabs::TabInterface* TabManagement::Snapshot::ResolveForMutation(
    const Tab& captured,
    bool require_layout) const {
  auto* tab = Resolve(captured);
  if (!tab || purposes::HasLivePurposeWork(*tab->GetContents())) {
    return nullptr;
  }
  if (require_layout &&
      (tab->GetGroup() != captured.group || tab->GetSplit() != captured.split ||
       tab->IsPinned() != captured.pinned)) {
    return nullptr;
  }
  return tab;
}

std::vector<TabManagement::Snapshot::Selected> TabManagement::Snapshot::Select(
    BrowserLevelAction action,
    const base::DictValue& params) const {
  base::ListValue single;
  const base::ListValue* ids = params.FindList("tabIds");
  if (action == BrowserLevelAction::kSwitchTab) {
    const std::string* id = params.FindString("tabId");
    if (!id) {
      return {};
    }
    single.Append(*id);
    ids = &single;
  }
  if (!ids || ids->empty() || ids->size() > kMaximumSelection) {
    return {};
  }

  std::set<std::string> unique;
  std::vector<Selected> selection;
  for (const base::Value& value : *ids) {
    const auto* id = value.GetIfString();
    if (!id || !unique.insert(*id).second) {
      return {};
    }
    auto it = tab_entries.find(*id);
    if (it == tab_entries.end() || !ResolveForMutation(it->second)) {
      return {};
    }
    selection.push_back(Selected{*id, &it->second});
  }
  return selection;
}

bool TabManagement::Snapshot::CanChangeCollections(
    tabs::TabInterface& tab,
    const std::vector<Selected>& selection,
    bool require_full_group) const {
  if (!tab.GetGroup() && !tab.GetSplit()) {
    return true;
  }
  for (tabs::TabInterface* sibling :
       tab.GetBrowserWindowInterface()->GetAllTabInterfaces()) {
    const bool same_group =
        tab.GetGroup() && sibling->GetGroup() == tab.GetGroup();
    const bool same_split =
        tab.GetSplit() && sibling->GetSplit() == tab.GetSplit();
    if (!same_group && !same_split) {
      continue;
    }
    auto* contents = sibling->GetContents();
    if (!IsEligibleContents(contents, profile.get()) ||
        purposes::HasLivePurposeWork(*contents)) {
      return false;
    }
    if ((same_split || require_full_group) &&
        std::ranges::none_of(selection, [sibling](const Selected& item) {
          return item.captured->handle == sibling->GetHandle();
        })) {
      return false;
    }
  }
  return true;
}

namespace {

void AddOutcome(base::ListValue& results,
                std::string_view id,
                std::string_view status) {
  base::DictValue item;
  item.Set("tabId", id);
  item.Set("status", status);
  results.Append(std::move(item));
}

base::DictValue Outcomes(base::ListValue items) {
  base::DictValue result;
  result.Set("tabs", std::move(items));
  return result;
}

}  // namespace

Result TabManagement::Snapshot::Apply(
    BrowserLevelAction action,
    const base::DictValue& params,
    const std::vector<Selected>& selection) const {
  using Action = BrowserLevelAction;
  base::ListValue results;
  if (action == Action::kSwitchTab) {
    auto* tab = ResolveForMutation(*selection.front().captured);
    if (!tab) {
      return base::unexpected(kUnavailable);
    }
    BrowserWindowInterface* window = tab->GetBrowserWindowInterface();
    TabStripModel* strip = window->GetTabStripModel();
    strip->ActivateTabAt(strip->GetIndexOfTab(tab));
    if (auto* live = GlobalBrowserCollection::GetInstance()->FindBrowserWithID(
            selection.front().captured->window);
        IsEligibleWindow(live, profile.get())) {
      live->GetWindow()->Activate();
      AddOutcome(results, selection.front().id, "ok");
    } else {
      AddOutcome(results, selection.front().id, "unavailable");
    }
    return Outcomes(std::move(results));
  }
  if (action == Action::kBookmarkTabs) {
    auto* model = BookmarkModelFactory::GetForBrowserContext(profile.get());
    if (!model || !model->loaded()) {
      return base::unexpected(kUnavailable);
    }
    for (const Selected& item : selection) {
      auto* tab = ResolveForMutation(*item.captured);
      const GURL url = UrlWithoutCredentials(item.captured->url);
      if (!tab ||
          !chrome::CanBookmarkCurrentTab(tab->GetBrowserWindowInterface()) ||
          !url.is_valid() ||
          !(url.SchemeIsHTTPOrHTTPS() || url.SchemeIsFile() ||
            url.SchemeIs(content::kChromeUIScheme))) {
        return base::unexpected(kUnavailable);
      }
    }
    for (const Selected& item : selection) {
      auto* tab = ResolveForMutation(*item.captured);
      if (!tab) {
        AddOutcome(results, item.id, "unavailable");
        continue;
      }
      const GURL url = UrlWithoutCredentials(item.captured->url);
      bookmarks::AddIfNotBookmarked(model, url, tab->GetContents()->GetTitle());
      AddOutcome(results, item.id,
                 model->IsBookmarked(url) ? "ok" : "unavailable");
    }
    return Outcomes(std::move(results));
  }
  if (action == Action::kSetTabsPinned) {
    auto pinned = params.FindBool("pinned");
    if (!pinned) {
      return base::unexpected(kUnavailable);
    }
    for (const Selected& item : selection) {
      auto* tab = ResolveForMutation(*item.captured);
      if (!tab || (tab->IsPinned() != *pinned &&
                   (tab->GetGroup() || tab->GetSplit()))) {
        return base::unexpected(kUnavailable);
      }
    }
    for (const Selected& item : selection) {
      auto* tab = ResolveForMutation(*item.captured);
      if (!tab) {
        AddOutcome(results, item.id, "unavailable");
        continue;
      }
      auto* strip = tab->GetBrowserWindowInterface()->GetTabStripModel();
      strip->SetTabPinned(strip->GetIndexOfTab(tab), *pinned);
      tab = ResolveForMutation(*item.captured, /*require_layout=*/false);
      AddOutcome(results, item.id,
                 tab && tab->IsPinned() == *pinned ? "ok" : "unavailable");
    }
    return Outcomes(std::move(results));
  }
  if (action == Action::kMoveTabs) {
    const std::string* id = params.FindString("destinationWindowId");
    auto destination = id ? windows.find(*id) : windows.end();
    auto* browsers = GlobalBrowserCollection::GetInstance();
    if (destination == windows.end() ||
        !IsEligibleWindow(browsers->FindBrowserWithID(destination->second),
                          profile.get())) {
      return base::unexpected(kUnavailable);
    }
    std::map<SessionID, std::vector<const Selected*>> by_source;
    for (const Selected& item : selection) {
      auto* tab = ResolveForMutation(*item.captured);
      if (!tab || item.captured->window == destination->second ||
          !CanChangeCollections(*tab, selection, /*require_full_group=*/true)) {
        return base::unexpected(kUnavailable);
      }
      by_source[item.captured->window].push_back(&item);
    }
    for (const auto& source : by_source) {
      const auto& entries = source.second;
      const auto group = entries.front()->captured->group;
      if (std::ranges::any_of(entries, [group](const Selected* item) {
            return item->captured->group != group;
          })) {
        return base::unexpected(kUnavailable);
      }
    }
    for (const auto& [source_id, entries] : by_source) {
      auto* source = browsers->FindBrowserWithID(source_id);
      auto* target = browsers->FindBrowserWithID(destination->second);
      std::vector<int> indices;
      if (IsEligibleWindow(source, profile.get()) &&
          IsEligibleWindow(target, profile.get())) {
        for (const Selected* item : entries) {
          auto* tab = ResolveForMutation(*item->captured);
          if (!tab || !CanChangeCollections(*tab, selection,
                                            /*require_full_group=*/true)) {
            break;
          }
          indices.push_back(source->GetTabStripModel()->GetIndexOfTab(tab));
        }
      }
      if (indices.size() == entries.size()) {
        std::ranges::sort(indices);
        if (const auto group = entries.front()->captured->group) {
          chrome::MoveGroupToExistingWindow(source, target, *group);
        } else {
          chrome::MoveTabsToExistingWindow(source, target, indices);
        }
      }
      for (const Selected* item : entries) {
        auto* contents = item->captured->contents.get();
        auto* tab = contents
                        ? tabs::TabInterface::MaybeGetFromContents(contents)
                        : nullptr;
        auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
        AddOutcome(results, item->id,
                   tab && tab->GetHandle() == item->captured->handle &&
                           window &&
                           window->GetSessionID() == destination->second
                       ? "ok"
                       : "unavailable");
      }
    }
    return Outcomes(std::move(results));
  }
  if (action != Action::kGroupTabs && action != Action::kUngroupTabs) {
    return base::unexpected(kUnavailable);
  }

  const Tab& first = *selection.front().captured;
  auto* window =
      GlobalBrowserCollection::GetInstance()->FindBrowserWithID(first.window);
  if (!IsEligibleWindow(window, profile.get())) {
    return base::unexpected(kUnavailable);
  }
  auto* strip = window->GetTabStripModel();
  if (!strip->group_model()) {
    return base::unexpected(kUnavailable);
  }

  std::vector<int> indices;
  for (const Selected& item : selection) {
    auto* tab = ResolveForMutation(*item.captured);
    if (!tab || item.captured->window != first.window ||
        (action == Action::kGroupTabs && tab->IsPinned() != first.pinned) ||
        !CanChangeCollections(*tab, selection, /*require_full_group=*/false)) {
      return base::unexpected(kUnavailable);
    }
    if (action == Action::kGroupTabs || tab->GetGroup()) {
      indices.push_back(strip->GetIndexOfTab(tab));
    }
  }

  std::optional<tab_groups::TabGroupId> target_group;
  std::ranges::sort(indices);
  if (action == Action::kUngroupTabs) {
    if (!indices.empty()) {
      strip->RemoveFromGroup(indices);
    }
  } else if (params.contains("groupId")) {
    const std::string* id = params.FindString("groupId");
    auto group = id ? groups.find(*id) : groups.end();
    if (params.contains("title") || group == groups.end() ||
        group->second.window != first.window ||
        !strip->group_model()->ContainsTabGroup(group->second.id)) {
      return base::unexpected(kUnavailable);
    }
    target_group = group->second.id;
    for (auto* member : window->GetAllTabInterfaces()) {
      if (member->GetGroup() != target_group) {
        continue;
      }
      auto* contents = member->GetContents();
      if (!IsEligibleContents(contents, profile.get()) ||
          purposes::HasLivePurposeWork(*contents) ||
          member->IsPinned() != first.pinned) {
        return base::unexpected(kUnavailable);
      }
    }
    strip->AddToExistingGroup(indices, *target_group);
  } else {
    const std::string* title = params.FindString("title");
    if (params.contains("title") && (!title || title->size() > 256)) {
      return base::unexpected(kUnavailable);
    }
    target_group = strip->AddToNewGroup(indices);
    if (strip->group_model()->ContainsTabGroup(*target_group)) {
      // Not Chromium's next colour: a group Magican makes stays off the
      // driver hues. The title picks the colour, else the group's id.
      const auto* visual =
          strip->group_model()->GetTabGroup(*target_group)->visual_data();
      const std::string color_key = title ? *title : target_group->ToString();
      strip->ChangeTabGroupVisuals(
          *target_group,
          tab_groups::TabGroupVisualData(
              title ? base::UTF8ToUTF16(*title) : visual->title(),
              automation::GroupColorFor(color_key), visual->is_collapsed()));
    }
  }
  for (const Selected& item : selection) {
    auto* tab = ResolveForMutation(*item.captured, /*require_layout=*/false);
    AddOutcome(results, item.id,
               tab && tab->GetGroup() == target_group ? "ok" : "unavailable");
  }
  return Outcomes(std::move(results));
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
    auto snapshot = base::MakeRefCounted<Snapshot>(*profile, *request_id);
    auto result = snapshot->Inventory();
    RememberSnapshot(session, std::move(snapshot));
    std::move(reply).Run(std::move(result));
    return;
  }
  const std::string* snapshot_id = params.FindString("snapshotId");
  auto it = snapshots_.find(SnapshotKey{session, *request_id});
  if (it == snapshots_.end() || !snapshot_id ||
      it->second->profile.get() != profile ||
      it->second->snapshot_id != *snapshot_id ||
      it->second->request_id != *request_id ||
      base::TimeTicks::Now() >= it->second->expires) {
    std::move(reply).Run(base::unexpected(kUnavailable));
    return;
  }
  // Keep the captured set alive across browser-side observers, including
  // callbacks that can close the control connection.
  scoped_refptr<Snapshot> snapshot = it->second;
  if (action == BrowserLevelAction::kFindDuplicateTabs) {
    std::move(reply).Run(snapshot->FindDuplicates(params));
    return;
  }
  const std::string* intent_id = params.FindString("intentId");
  if (!intent_id || intent_id->empty() || intent_id->size() > 128 ||
      consumed_intents_.size() >= kMaximumConsumedIntents ||
      !consumed_intents_.insert(*intent_id).second) {
    std::move(reply).Run(base::unexpected(kUnavailable));
    return;
  }
  if (action == BrowserLevelAction::kCloseTabs) {
    StartClose(session, std::move(snapshot), params, std::move(reply));
    return;
  }
  auto selection = snapshot->Select(action, params);
  if (selection.empty()) {
    std::move(reply).Run(base::unexpected(kUnavailable));
    return;
  }
  std::move(reply).Run(snapshot->Apply(action, params, selection));
}

tabs::TabInterface* TabManagement::Snapshot::ResolveForClose(
    const Selected& item,
    const std::vector<Selected>& selection) const {
  auto* tab = ResolveForMutation(*item.captured);
  if (!tab || tab->GetSplit() ||
      !CanChangeCollections(*tab, selection, /*require_full_group=*/false) ||
      !tab->GetBrowserWindowInterface()->GetTabStripModel()->IsTabClosable(
          tab)) {
    return nullptr;
  }
  return tab;
}

tabs::TabInterface* TabManagement::Snapshot::ResolveUndoableClose(
    const Selected& item,
    const std::vector<Selected>& selection) const {
  auto* tab = ResolveForClose(item, selection);
  return tab && chrome::BrowserTabStripModelDelegate::CanCreateHistoricalTab(
                    tab->GetBrowserWindowInterface(), tab->GetContents())
             ? tab
             : nullptr;
}

BrowserWindowInterface* TabManagement::Snapshot::FindUndoWindow(
    SessionID anchor,
    const std::vector<Selected>& selection,
    bool before_close) const {
  if (!profile || !TabRestoreServiceFactory::GetForProfile(profile.get())) {
    return nullptr;
  }
  auto can_show_undo = [&](BrowserWindowInterface* window) {
    if (!IsEligibleWindow(window, profile.get()) ||
        window->GetTabStripModel()->empty()) {
      return false;
    }
    if (before_close) {
      // A close must leave a regular window that can display the Undo toast.
      const SessionID window_id = window->GetSessionID();
      if (std::ranges::count_if(selection, [window_id](const Selected& item) {
            return item.captured->window == window_id;
          }) >= window->GetTabStripModel()->count()) {
        return false;
      }
    }
    auto* toast = ToastController::From(window);
    return toast && toast->CanShowToast(ToastId::kMagicanTabsClosed);
  };
  auto* anchor_window =
      GlobalBrowserCollection::GetInstance()->FindBrowserWithID(anchor);
  if (can_show_undo(anchor_window)) {
    return anchor_window;
  }
  // The anchor is closing or gone. Intentionally prefer activation order
  // so the user can see Undo in the most recently active surviving window.
  BrowserWindowInterface* fallback = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation(
      [&](BrowserWindowInterface* window) {
        if (can_show_undo(window)) {
          fallback = window;
          return false;
        }
        return true;
      });
  return fallback;
}

void TabManagement::StartClose(AutomationSession* session,
                               scoped_refptr<Snapshot> snapshot,
                               const base::DictValue& params,
                               AutomationHost::ControlReply reply) {
  const auto requested =
      snapshot->Select(BrowserLevelAction::kCloseTabs, params);
  if (pending_close_ || requested.empty() ||
      requested.size() > kMaximumCloseSelection) {
    std::move(reply).Run(base::unexpected(kUnavailable));
    return;
  }

  std::vector<Snapshot::Selected> selection;
  std::vector<TabManagementClose::Row> rows;
  base::ListValue excluded;
  std::map<SessionID, size_t> window_numbers;
  BrowserWindowInterface* anchor = nullptr;
  for (const auto& item : requested) {
    auto* tab = snapshot->ResolveForClose(item, requested);
    if (!tab) {
      std::move(reply).Run(base::unexpected(kUnavailable));
      return;
    }

    auto* window = tab->GetBrowserWindowInterface();
    if (!chrome::BrowserTabStripModelDelegate::CanCreateHistoricalTab(
            window, tab->GetContents())) {
      base::DictValue outcome;
      outcome.Set("tabId", item.id);
      outcome.Set("status", "unavailable");
      outcome.Set("reason", "no_restore_entry");
      excluded.Append(std::move(outcome));
      continue;
    }

    selection.push_back(item);
    if (!anchor) {
      anchor = window;
    }
    const int index = window->GetTabStripModel()->GetIndexOfTab(tab);
    std::u16string title = gfx::TruncateString(
        base::CollapseWhitespace(tab->GetContents()->GetTitle(), false),
        kMaximumPreviewLength, gfx::CHARACTER_BREAK);
    base::i18n::SanitizeUserSuppliedString(&title);

    std::u16string url = gfx::TruncateString(
        base::UTF8ToUTF16(UrlWithoutCredentials(item.captured->url).spec()),
        kMaximumPreviewLength, gfx::CHARACTER_BREAK);
    base::i18n::SanitizeUserSuppliedString(&url);
    const auto number =
        window_numbers
            .try_emplace(item.captured->window, window_numbers.size() + 1)
            .first->second;
    rows.push_back(
        {item.id, l10n_util::GetStringFUTF16(IDS_MAGICAN_TABS_CLOSE_ITEM,
                                             base::NumberToString16(number),
                                             base::NumberToString16(index + 1),
                                             title, url)});
  }

  if (!anchor) {
    auto result = Outcomes(std::move(excluded));
    result.Set("undoAvailable", false);
    std::move(reply).Run(std::move(result));
    return;
  }

  const SessionID anchor_id = anchor->GetSessionID();
  if (!snapshot->FindUndoWindow(anchor_id, selection, /*before_close=*/true)) {
    std::move(reply).Run(base::unexpected(kUnavailable));
    return;
  }

  close_session_ = session;
  close_request_id_ = snapshot->request_id;
  pending_close_ = std::make_unique<TabManagementClose>(
      std::move(rows), std::move(excluded),
      base::BindRepeating(
          [](const scoped_refptr<Snapshot>& snapshot,
             const std::vector<Snapshot::Selected>& selection, size_t index) {
            return snapshot->ResolveUndoableClose(selection[index], selection);
          },
          snapshot, selection),
      base::BindRepeating(
          [](const scoped_refptr<Snapshot>& snapshot,
             const std::vector<Snapshot::Selected>& selection,
             SessionID anchor) {
            return snapshot->FindUndoWindow(anchor, selection,
                                            /*before_close=*/false);
          },
          snapshot, selection, anchor_id),
      base::BindRepeating(
          [](base::WeakPtr<TabManagement> management,
             const scoped_refptr<Snapshot>& snapshot,
             const std::vector<Snapshot::Selected>& selection,
             SessionID anchor) {
            if (!management) {
              return false;
            }
            auto it = management->snapshots_.find(TabManagement::SnapshotKey{
                management->close_session_.get(), snapshot->request_id});
            if (it == management->snapshots_.end() || it->second != snapshot ||
                base::TimeTicks::Now() >= snapshot->expires ||
                !snapshot->FindUndoWindow(anchor, selection,
                                          /*before_close=*/true)) {
              return false;
            }
            return std::ranges::all_of(
                selection, [&](const Snapshot::Selected& item) {
                  return snapshot->ResolveUndoableClose(item, selection);
                });
          },
          weak_factory_.GetWeakPtr(), snapshot, selection, anchor_id),
      base::BindOnce(&TabManagement::OnCloseFinished,
                     weak_factory_.GetWeakPtr(), std::move(reply)));
  pending_close_->Show(*anchor, snapshot->expires - base::TimeTicks::Now());
}

void TabManagement::OnCloseFinished(AutomationHost::ControlReply reply,
                                    base::DictValue result) {
  pending_close_.reset();
  close_session_ = nullptr;
  close_request_id_.clear();
  std::move(reply).Run(std::move(result));
}

void TabManagement::RememberSnapshot(AutomationSession* session,
                                     scoped_refptr<Snapshot> snapshot) {
  const auto now = base::TimeTicks::Now();
  for (auto it = snapshots_.begin(); it != snapshots_.end();) {
    if (it->second->expires <= now) {
      it = snapshots_.erase(it);
    } else {
      ++it;
    }
  }
  const std::string request_id = snapshot->request_id;
  snapshots_.insert_or_assign(SnapshotKey{session, request_id},
                              std::move(snapshot));
  // Drop the oldest turn on this connection once the cap is hit. The snapshot
  // just stored, and a close that is still confirming, stay.
  constexpr size_t kMaxSnapshotsPerSession = 8;
  while (true) {
    size_t count = 0;
    std::optional<SnapshotKey> oldest;
    base::TimeTicks oldest_expires = base::TimeTicks::Max();
    for (const auto& [key, stored] : snapshots_) {
      if (key.session != session) {
        continue;
      }
      ++count;
      const bool just_stored = key.request_id == request_id;
      const bool confirming =
          close_session_ == session && key.request_id == close_request_id_;
      if (just_stored || confirming) {
        continue;
      }
      if (!oldest || stored->expires < oldest_expires) {
        oldest = key;
        oldest_expires = stored->expires;
      }
    }
    if (count <= kMaxSnapshotsPerSession || !oldest) {
      return;
    }
    snapshots_.erase(*oldest);
  }
}

void TabManagement::ForgetContents(const content::WebContents* contents) {
  std::erase_if(snapshots_, [contents](const auto& entry) {
    return std::ranges::any_of(entry.second->tab_entries,
                               [contents](const auto& tab) {
                                 return tab.second.contents.get() == contents;
                               });
  });
}

void TabManagement::ForgetSession(AutomationSession* session) {
  for (auto it = snapshots_.begin(); it != snapshots_.end();) {
    if (it->first.session == session) {
      it = snapshots_.erase(it);
    } else {
      ++it;
    }
  }
  if (close_session_ == session) {
    close_session_ = nullptr;
    close_request_id_.clear();
    pending_close_->CancelIfUnconfirmed();
  }
}

}  // namespace magican::tabs_ui
