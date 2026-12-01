// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/browser_automation_host.h"

#include <algorithm>
#include <array>
#include <utility>

#include "base/functional/bind.h"
#include "base/notreached.h"
#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/version_info/version_info.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/magican/automation/cookie_scope.h"
#include "chrome/browser/magican/automation/surface_title.h"
#include "chrome/browser/magican/automation/tab_attachment.h"
#include "chrome/browser/magican/automation/url_policy.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/tab_groups/tab_group_color.h"
#include "components/tab_groups/tab_group_visual_data.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/base/base_window.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/gfx/geometry/rect.h"
#include "url/gurl.h"

namespace magican::automation {

namespace {

// A window of its own is this size (automation_surface.js:25).
constexpr int kOwnWindowWidth = 1280;
constexpr int kOwnWindowHeight = 800;

// kGroupColorNames' order, the extension's (automation_surface.js:23).
// A std::array: it is indexed at run time (unsafe-buffers,
// docs/unsafe_buffers.md).
constexpr auto kGroupColors = std::to_array<tab_groups::TabGroupColorId>({
    tab_groups::TabGroupColorId::kBlue,
    tab_groups::TabGroupColorId::kRed,
    tab_groups::TabGroupColorId::kYellow,
    tab_groups::TabGroupColorId::kGreen,
    tab_groups::TabGroupColorId::kPink,
    tab_groups::TabGroupColorId::kPurple,
    tab_groups::TabGroupColorId::kCyan,
    tab_groups::TabGroupColorId::kOrange,
    tab_groups::TabGroupColorId::kGrey,
});
static_assert(kGroupColors.size() == kGroupColorNames.size());

// ⏸ while the run waits for the owner, ✓ when it is done; failure clears the
// mark (extension_messages.js:392-406).
GroupMark MarkFor(const LaneStatus* status) {
  if (!status) {
    return GroupMark::kNone;
  }
  switch (status->status) {
    case LaneRunStatus::kPaused:
    case LaneRunStatus::kWaitingUser:
      return GroupMark::kWaiting;
    case LaneRunStatus::kSucceeded:
      return GroupMark::kDone;
    case LaneRunStatus::kRunning:
    case LaneRunStatus::kWaitingChildren:
    case LaneRunStatus::kFailed:
      return GroupMark::kNone;
  }
  NOTREACHED();
}

// The window `contents` is a tab of, and its index there.
std::optional<std::pair<BrowserWindowInterface*, int>> PlaceOf(
    content::WebContents* contents) {
  tabs::TabInterface* tab =
      contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  BrowserWindowInterface* window =
      tab ? tab->GetBrowserWindowInterface() : nullptr;
  if (!window) {
    return std::nullopt;
  }
  const int index = window->GetTabStripModel()->GetIndexOfTab(tab);
  if (index == TabStripModel::kNoTab) {
    return std::nullopt;
  }
  return std::make_pair(window, index);
}

}  // namespace

// Watches one owned tab's WebContents.
class BrowserAutomationHost::TabWatcher : public content::WebContentsObserver {
 public:
  TabWatcher(BrowserAutomationHost* owner,
             TabKey tab,
             content::WebContents* contents)
      : content::WebContentsObserver(contents), owner_(owner), tab_(tab) {}

  // O3: every tab an owned page opens joins its lane, as the extension's
  // webNavigation.onCreatedNavigationTarget ledger did (tabs.js:49-61),
  // noopener popups included.
  void DidOpenRequestedURL(content::WebContents* new_contents,
                           content::RenderFrameHost* source_render_frame_host,
                           const GURL& url,
                           const content::Referrer& referrer,
                           WindowOpenDisposition disposition,
                           ui::PageTransition transition,
                           bool started_from_context_menu,
                           bool renderer_initiated) override {
    // Only the page opens popups for the lane. "Open link in new tab" and
    // other browser-initiated openings are the user's: the context menu
    // calls WebContents::OpenURL browser-initiated with the context-menu
    // flag (render_view_context_menu.cc:3940-3964).
    if (started_from_context_menu || !renderer_initiated) {
      return;
    }
    owner_->OnPopupOpened(tab_, new_contents);
  }

  // Cookie scope B2: every document a frame of the tab commits, main frame
  // and iframes alike, as content's own Network.getCookies counts every
  // frame's URL.
  void DidFinishNavigation(content::NavigationHandle* handle) override {
    if (handle->HasCommitted() && !handle->IsErrorPage()) {
      owner_->OnNavigationCommitted(tab_, handle->GetURL());
    }
  }

  void WebContentsDestroyed() override {
    // Deletes `this`.
    owner_->OnContentsDestroyed(tab_);
  }

 private:
  const raw_ptr<BrowserAutomationHost> owner_;
  const TabKey tab_;
};

// Watches a popup that window.open created before it had a tab:
// WebContentsImpl::CreateNewWindow notifies DidOpenRequestedURL while the
// new contents is still pending, before the browser inserts it into a tab
// strip (content/browser/web_contents/web_contents_impl.cc:5925-5944).
class BrowserAutomationHost::PendingPopupWatcher
    : public content::WebContentsObserver {
 public:
  PendingPopupWatcher(BrowserAutomationHost* owner,
                      TabKey opener,
                      std::optional<TabKey> owner_tab,
                      content::WebContents* contents)
      : content::WebContentsObserver(contents),
        owner_(owner),
        opener_(opener),
        owner_tab_(owner_tab) {}

  TabKey opener() const { return opener_; }
  // The owner's active tab when the popup was opened, before it took focus.
  std::optional<TabKey> owner_tab() const { return owner_tab_; }

  void DidStartNavigation(content::NavigationHandle* handle) override {
    // May delete `this`.
    owner_->TryClaimPendingPopup(web_contents());
  }
  void DidFinishNavigation(content::NavigationHandle* handle) override {
    // May delete `this`.
    owner_->TryClaimPendingPopup(web_contents());
  }
  void WebContentsDestroyed() override {
    // Deletes `this`.
    owner_->ForgetPendingPopup(web_contents());
  }

 private:
  const raw_ptr<BrowserAutomationHost> owner_;
  const TabKey opener_;
  const std::optional<TabKey> owner_tab_;
};

BrowserAutomationHost::BrowserAutomationHost() {
  // The host is created after the browser starts (PostBrowserStart), when
  // the startup profile is loaded: pin it now, not whenever a client first
  // asks. Explicit selection is a C1 decision (see the status file).
  AutomationProfile();
  registry_.observers().AddStatusObserver(this);
}

BrowserAutomationHost::~BrowserAutomationHost() {
  registry_.observers().RemoveStatusObserver(this);
}

Profile* BrowserAutomationHost::AutomationProfile() {
  if (profile_) {
    return profile_;
  }
  Profile* profile = nullptr;
  if (profile_path_.empty()) {
    // First choice. GetLastUsedProfile() may load a profile with blocking I/O
    // on the UI thread (profile_manager.h:82-92); a loaded one is enough.
    Profile* last_used = ProfileManager::GetLastUsedProfileIfLoaded();
    if (!last_used) {
      return nullptr;
    }
    profile = last_used->GetOriginalProfile();
    profile_path_ = profile->GetPath();
  } else {
    // The pinned profile, if it is loaded again; never another one.
    ProfileManager* manager = g_browser_process->profile_manager();
    profile = manager ? manager->GetProfileByPath(profile_path_) : nullptr;
    if (!profile) {
      return nullptr;
    }
  }
  profile_ = profile;
  profile_observation_.Observe(profile_.get());
  return profile_;
}

void BrowserAutomationHost::OnProfileWillBeDestroyed(Profile* profile) {
  if (profile == profile_) {
    profile_observation_.Reset();
    profile_ = nullptr;
  }
}

tabs::TabInterface* BrowserAutomationHost::AutomatableTab(
    content::WebContents* contents) {
  if (!contents) {
    return nullptr;
  }
  // Only regular tabs of the automation profile: no incognito, no other
  // profile, no devtools or app windows without a tab.
  Profile* profile = AutomationProfile();
  if (!profile ||
      Profile::FromBrowserContext(contents->GetBrowserContext()) != profile) {
    return nullptr;
  }
  return tabs::TabInterface::MaybeGetFromContents(contents);
}

LaneRegistry& BrowserAutomationHost::registry() {
  return registry_;
}

std::string BrowserAutomationHost::BrowserProduct() {
  return base::StrCat(
      {version_info::GetProductName(), "/", version_info::GetVersionNumber()});
}

std::optional<TabTarget> BrowserAutomationHost::TargetFor(
    content::WebContents* contents) {
  // A popup seen for the first time since it got its tab joins its lane
  // before it is listed.
  TryClaimPendingPopup(contents);
  tabs::TabInterface* tab = AutomatableTab(contents);
  if (!tab) {
    return std::nullopt;
  }
  scoped_refptr<content::DevToolsAgentHost> agent_host =
      content::DevToolsAgentHost::GetOrCreateFor(contents);
  if (!agent_host) {
    return std::nullopt;
  }
  const GURL url = contents->GetLastCommittedURL();
  // F3: a tab the client cannot attach to is not listed either.
  if (!MayAttachToURL(url, /*is_webui=*/contents->GetWebUI() != nullptr)) {
    return std::nullopt;
  }
  TabTarget target;
  target.target_id = agent_host->GetId();
  target.tab = tab->GetHandle().raw_value();
  target.url = url.spec();
  target.title = base::UTF16ToUTF8(contents->GetTitle());
  Watch(target.tab, contents);
  return target;
}

std::vector<TabTarget> BrowserAutomationHost::ListTabs() {
  std::vector<TabTarget> targets;
  for (const scoped_refptr<content::DevToolsAgentHost>& agent_host :
       content::DevToolsAgentHost::GetOrCreateAll()) {
    if (agent_host->GetType() != content::DevToolsAgentHost::kTypePage) {
      continue;
    }
    content::WebContents* contents = agent_host->GetWebContents();
    // Only a tab's own main-frame host; prerendered pages and frames have
    // their own hosts.
    if (!contents ||
        content::DevToolsAgentHost::GetOrCreateFor(contents) != agent_host) {
      continue;
    }
    if (std::optional<TabTarget> target = TargetFor(contents)) {
      targets.push_back(std::move(*target));
    }
  }
  return targets;
}

std::optional<TabTarget> BrowserAutomationHost::FindTarget(
    std::string_view target_id) {
  scoped_refptr<content::DevToolsAgentHost> agent_host =
      content::DevToolsAgentHost::GetForId(std::string(target_id));
  if (!agent_host) {
    return std::nullopt;
  }
  content::WebContents* contents = agent_host->GetWebContents();
  if (!contents ||
      content::DevToolsAgentHost::GetOrCreateFor(contents) != agent_host) {
    return std::nullopt;
  }
  return TargetFor(contents);
}

std::optional<TabTarget> BrowserAutomationHost::CreateTab(
    const std::string& lane,
    const std::string& url,
    bool background) {
  Profile* profile = AutomationProfile();
  if (!profile) {
    return std::nullopt;
  }
  // A task tab never takes the owner's focus, so `background` is moot
  // (actions_tabs_windows.js:92).
  content::WebContents* contents = nullptr;
  if (BrowserWindowInterface* window = LiveSurfaceWindow(lane)) {
    NavigateParams params(window, GURL(url), ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
    params.disposition = WindowOpenDisposition::kNewBackgroundTab;
    params.group = surfaces_[lane].group;
    Navigate(&params);
    contents = params.navigated_or_inserted_contents;
  } else {
    contents = OpenInNewSurface(lane, profile, GURL(url));
  }
  return TargetFor(contents);
}

BrowserWindowInterface* BrowserAutomationHost::LiveSurfaceWindow(
    const std::string& lane) {
  auto it = surfaces_.find(lane);
  if (it == surfaces_.end()) {
    return nullptr;
  }
  BrowserWindowInterface* window =
      GlobalBrowserCollection::GetInstance()->FindBrowserWithID(
          it->second.window);
  // forget_thread_window: a closed window is made again (cdp_proxy.rs:2498).
  // So is a group the user ungrouped or closed.
  if (!window || window->GetProfile() != AutomationProfile() ||
      (it->second.group &&
       !window->GetTabStripModel()->group_model()->ContainsTabGroup(
           *it->second.group))) {
    surfaces_.erase(it);
    return nullptr;
  }
  return window;
}

content::WebContents* BrowserAutomationHost::OpenInNewSurface(
    const std::string& lane,
    Profile* profile,
    const GURL& url) {
  // TODO(magican): the lane's surface kind and focus come from
  // Magican.grantLane (contract v1 §4.1), once C1 approves it; until then
  // every lane is `auto` and unfocused.
  //
  // auto / in_window: a background tab in the owner's last active normal
  // window, in a new group (automation_surface.js:158-179).
  BrowserWindowInterface* owner =
      ProfileBrowserCollection::GetForProfile(profile)->FindTabbedBrowser();
  if (owner && owner->GetProfile() == profile &&
      owner->GetTabStripModel()->SupportsTabGroups()) {
    NavigateParams params(owner, GURL(url), ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
    params.disposition = WindowOpenDisposition::kNewBackgroundTab;
    Navigate(&params);
    content::WebContents* contents = params.navigated_or_inserted_contents;
    // The tab may have landed in another window (Navigate() picks one that
    // can take tabs): the surface is where it is.
    std::optional<tab_groups::TabGroupId> group = GroupNewTab(lane, contents);
    std::optional<std::pair<BrowserWindowInterface*, int>> place =
        PlaceOf(contents);
    if (group && place) {
      surfaces_[lane] = {place->first->GetSessionID(), group,
                         /*in_owner_window=*/true};
    }
    return contents;
  }

  // own_window_group: a 1280x800 window of its own that does not take focus,
  // its tabs grouped.
  if (GetBrowserWindowCreationStatusForProfile(*profile) !=
      BrowserWindowInterface::CreationStatus::kOk) {
    return nullptr;
  }
  BrowserWindowCreateParams create_params(BrowserWindowInterface::TYPE_NORMAL,
                                          *profile,
                                          /*from_user_gesture=*/false);
  // Only the size is the extension's (windows.create with width and height,
  // automation_surface.js:25); the browser places the window.
  create_params.initial_bounds =
      gfx::Rect(0, 0, kOwnWindowWidth, kOwnWindowHeight);
  create_params.initial_origin_specified =
      BrowserWindowCreateParams::ValueSpecified::kUnspecified;
  BrowserWindowInterface* window =
      CreateBrowserWindow(std::move(create_params));
  if (!window) {
    return nullptr;
  }
  NavigateParams params(window, GURL(url), ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
  // The window's first tab; the window shows without taking focus.
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindowInactive;
  Navigate(&params);
  content::WebContents* contents = params.navigated_or_inserted_contents;
  if (!contents || params.browser != window) {
    // Nothing opened in the new window: it would stay hidden and empty.
    window->GetWindow()->Close();
    return contents;
  }
  LaneSurface surface;
  surface.window = window->GetSessionID();
  if (window->GetTabStripModel()->SupportsTabGroups()) {
    surface.group = GroupNewTab(lane, contents);
  }
  surfaces_[lane] = surface;
  return contents;
}

std::optional<tab_groups::TabGroupId> BrowserAutomationHost::GroupNewTab(
    const std::string& lane,
    content::WebContents* contents) {
  std::optional<std::pair<BrowserWindowInterface*, int>> place =
      PlaceOf(contents);
  if (!place) {
    return std::nullopt;
  }
  TabStripModel* strip = place->first->GetTabStripModel();
  if (!strip->SupportsTabGroups()) {
    return std::nullopt;
  }
  const tab_groups::TabGroupId group = strip->AddToNewGroup({place->second});
  // TODO(magican): the label Magician names in Magican.grantLane (contract
  // v1 §4.1); until then the default.
  strip->ChangeTabGroupVisuals(
      group, tab_groups::TabGroupVisualData(
                 GroupTitle(DefaultLaneLabel(lane),
                            MarkFor(registry_.observers().GetStatus(lane))),
                 kGroupColors[GroupColorIndex(lane)]));
  return group;
}

void BrowserAutomationHost::JoinLaneGroup(const std::string& lane,
                                          tabs::TabInterface* tab) {
  BrowserWindowInterface* window = LiveSurfaceWindow(lane);
  if (!window || !surfaces_[lane].group ||
      tab->GetBrowserWindowInterface() != window) {
    return;
  }
  const int index = window->GetTabStripModel()->GetIndexOfTab(tab);
  if (index != TabStripModel::kNoTab &&
      tab->GetGroup() != surfaces_[lane].group) {
    window->GetTabStripModel()->AddToExistingGroup({index},
                                                   *surfaces_[lane].group);
  }
}

std::optional<TabKey> BrowserAutomationHost::OwnerActiveTab(TabKey opener) {
  tabs::TabInterface* opener_tab = tabs::TabHandle(opener).Get();
  BrowserWindowInterface* window =
      opener_tab ? opener_tab->GetBrowserWindowInterface() : nullptr;
  tabs::TabInterface* active =
      window ? window->GetTabStripModel()->GetActiveTab() : nullptr;
  if (!active) {
    return std::nullopt;
  }
  const TabKey key = active->GetHandle().raw_value();
  if (registry_.LaneOf(key)) {
    return std::nullopt;
  }
  return key;
}

void BrowserAutomationHost::ReturnOwnerTab(const std::string& lane,
                                           tabs::TabInterface* popup,
                                           std::optional<TabKey> owner_tab) {
  auto surface = surfaces_.find(lane);
  if (!owner_tab || !popup->IsActivated() || surface == surfaces_.end() ||
      !surface->second.in_owner_window) {
    return;
  }
  tabs::TabInterface* owner = tabs::TabHandle(*owner_tab).Get();
  BrowserWindowInterface* window =
      owner ? owner->GetBrowserWindowInterface() : nullptr;
  if (!window || window != popup->GetBrowserWindowInterface()) {
    return;
  }
  const int index = window->GetTabStripModel()->GetIndexOfTab(owner);
  if (index != TabStripModel::kNoTab) {
    window->GetTabStripModel()->ActivateTabAt(index);
  }
}

void BrowserAutomationHost::RetitleGroup(const std::string& lane) {
  BrowserWindowInterface* window = LiveSurfaceWindow(lane);
  if (!window || !surfaces_[lane].group) {
    return;
  }
  // Only the title changes, as the extension's tabGroups.update({title})
  // did (automation_surface.js:250-258): the user's colour and collapsed
  // state stay.
  TabStripModel* strip = window->GetTabStripModel();
  const tab_groups::TabGroupId group = *surfaces_[lane].group;
  tab_groups::TabGroupVisualData visuals =
      *strip->group_model()->GetTabGroup(group)->visual_data();
  const std::u16string title = GroupTitle(
      DefaultLaneLabel(lane), MarkFor(registry_.observers().GetStatus(lane)));
  if (visuals.title() == title) {
    return;
  }
  visuals.SetTitle(title);
  strip->ChangeTabGroupVisuals(group, std::move(visuals));
}

void BrowserAutomationHost::ReleaseLaneSurface(
    const std::string& lane,
    const std::vector<TabKey>& tabs) {
  BrowserWindowInterface* window = LiveSurfaceWindow(lane);
  if (window && surfaces_[lane].group) {
    const tab_groups::TabGroupId group = *surfaces_[lane].group;
    for (TabKey key : tabs) {
      tabs::TabInterface* tab = tabs::TabHandle(key).Get();
      if (!tab || tab->GetBrowserWindowInterface() != window ||
          tab->GetGroup() != group) {
        continue;
      }
      // Indices move as tabs leave; look each one up afresh.
      const int index = window->GetTabStripModel()->GetIndexOfTab(tab);
      if (index != TabStripModel::kNoTab) {
        window->GetTabStripModel()->RemoveFromGroup({index});
      }
    }
  }
  surfaces_.erase(lane);
}

void BrowserAutomationHost::OnLaneStatusChanged(const LaneStatus& status) {
  RetitleGroup(status.lane);
}

void BrowserAutomationHost::OnLaneStatusCleared(const std::string& lane) {
  RetitleGroup(lane);
}

bool BrowserAutomationHost::CloseTab(TabKey tab) {
  tabs::TabInterface* tab_interface = tabs::TabHandle(tab).Get();
  if (!tab_interface || !AutomatableTab(tab_interface->GetContents())) {
    return false;
  }
  tab_interface->Close();
  return true;
}

std::unique_ptr<TabChannel> BrowserAutomationHost::Attach(
    const TabTarget& target,
    TabChannelClient* client) {
  return TabAttachment::Create(
      content::DevToolsAgentHost::GetForId(target.target_id), client);
}

void BrowserAutomationHost::Watch(TabKey tab, content::WebContents* contents) {
  auto it = watchers_.find(tab);
  if (it != watchers_.end() && it->second->web_contents() == contents) {
    return;
  }
  watchers_[tab] = std::make_unique<TabWatcher>(this, tab, contents);
}

void BrowserAutomationHost::OnPopupOpened(TabKey opener,
                                          content::WebContents* popup) {
  if (!registry_.LaneOf(opener)) {
    return;
  }
  tabs::TabInterface* popup_tab = AutomatableTab(popup);
  if (!popup_tab) {
    // window.open: not in a tab strip yet. Claim it once it is.
    if (FindPendingPopup(popup) == pending_popups_.end()) {
      // Not inserted yet, so the owner's tab is still the active one.
      pending_popups_.push_back(std::make_unique<PendingPopupWatcher>(
          this, opener, OwnerActiveTab(opener), popup));
    }
    return;
  }
  const TabKey popup_key = popup_tab->GetHandle().raw_value();
  if (std::optional<std::string> lane =
          registry_.ClaimPopup(opener, popup_key)) {
    Watch(popup_key, popup);
    RecordCurrentSites(popup_key, popup);
    JoinLaneGroup(*lane, popup_tab);
  }
}

void BrowserAutomationHost::TryClaimPendingPopup(
    content::WebContents* popup) {
  auto it = FindPendingPopup(popup);
  if (it == pending_popups_.end()) {
    return;
  }
  tabs::TabInterface* popup_tab = AutomatableTab(popup);
  if (!popup_tab) {
    return;
  }
  const TabKey opener = (*it)->opener();
  const std::optional<TabKey> owner_tab = (*it)->owner_tab();
  // Deletes the watcher, which may be the caller.
  pending_popups_.erase(it);
  const TabKey popup_key = popup_tab->GetHandle().raw_value();
  if (std::optional<std::string> lane =
          registry_.ClaimPopup(opener, popup_key)) {
    Watch(popup_key, popup);
    RecordCurrentSites(popup_key, popup);
    JoinLaneGroup(*lane, popup_tab);
    ReturnOwnerTab(*lane, popup_tab, owner_tab);
  }
}

void BrowserAutomationHost::ForgetPendingPopup(content::WebContents* popup) {
  auto it = FindPendingPopup(popup);
  if (it != pending_popups_.end()) {
    pending_popups_.erase(it);
  }
}

std::vector<std::unique_ptr<BrowserAutomationHost::PendingPopupWatcher>>::
    iterator
    BrowserAutomationHost::FindPendingPopup(content::WebContents* popup) {
  return std::ranges::find_if(
      pending_popups_,
      [popup](const std::unique_ptr<PendingPopupWatcher>& watcher) {
        return watcher->web_contents() == popup;
      });
}

void BrowserAutomationHost::OnNavigationCommitted(TabKey tab,
                                                  const GURL& url) {
  if (std::optional<std::string> site = SiteForUrl(url)) {
    registry_.AddSite(tab, std::move(*site));
  }
}

void BrowserAutomationHost::RecordCurrentSites(TabKey tab,
                                               content::WebContents* contents) {
  contents->ForEachRenderFrameHost([this, tab](content::RenderFrameHost* rfh) {
    OnNavigationCommitted(tab, rfh->GetLastCommittedURL());
  });
}

void BrowserAutomationHost::OnContentsDestroyed(TabKey tab) {
  watchers_.erase(tab);
  // A discarded or replaced tab keeps its handle with new contents; only a
  // tab that is really gone loses its ownership (O7). Check once the swap
  // has finished.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&BrowserAutomationHost::CheckTabAfterContentsDestroyed,
                     weak_factory_.GetWeakPtr(), tab));
}

void BrowserAutomationHost::CheckTabAfterContentsDestroyed(TabKey tab) {
  tabs::TabInterface* tab_interface = tabs::TabHandle(tab).Get();
  if (tab_interface && tab_interface->GetContents()) {
    Watch(tab, tab_interface->GetContents());
    return;
  }
  registry_.DropTab(tab);
}

}  // namespace magican::automation
