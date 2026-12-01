// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/browser_automation_host.h"

#include <algorithm>
#include <utility>

#include "base/functional/bind.h"
#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/version_info/version_info.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/magican/automation/cookie_scope.h"
#include "chrome/browser/magican/automation/tab_attachment.h"
#include "chrome/browser/magican/automation/url_policy.h"
#include "chrome/browser/magican/menus/contextual_assist_control.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "url/gurl.h"

namespace magican::automation {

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
                      content::WebContents* contents)
      : content::WebContentsObserver(contents),
        owner_(owner),
        opener_(opener) {}

  TabKey opener() const { return opener_; }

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
};

BrowserAutomationHost::BrowserAutomationHost() {
  // The host is created after the browser starts (PostBrowserStart), when
  // the startup profile is loaded: pin it now, not whenever a client first
  // asks. Explicit selection is a C1 decision (see the status file).
  AutomationProfile();
  magican::menus::SetAutomationLink(this);
}

BrowserAutomationHost::~BrowserAutomationHost() {
  if (magican::menus::GetAutomationLink() == this) {
    magican::menus::SetAutomationLink(nullptr);
  }
}

bool BrowserAutomationHost::ContextualAssistAvailable() {
  return magican::menus::IsNativeAutomationEnabled();
}

void BrowserAutomationHost::ProbeContextualAssist(ControlReply reply) {
  magican::menus::ProbeContextualAssist(AutomationProfile(), std::move(reply));
}

void BrowserAutomationHost::CaptureContextualAssistTab(
    std::optional<int> tab_id,
    ControlReply reply) {
  magican::menus::CaptureContextualAssistTab(AutomationProfile(), tab_id,
                                             std::move(reply));
}

void BrowserAutomationHost::OnControlSessionOpened(
    AutomationSession* session) {
  control_sessions_.push_back(session);
}

void BrowserAutomationHost::OnControlSessionClosed(
    AutomationSession* session) {
  std::erase(control_sessions_, session);
}

Profile* BrowserAutomationHost::GetAutomationProfile() {
  return AutomationProfile();
}

bool BrowserAutomationHost::SendControlEvent(std::string_view method,
                                             const base::DictValue& params) {
  // Every open control connection gets it; Magician dedupes on the payload's
  // capture_id (notes.rs:2524-2577). Sending never closes a session
  // synchronously, so the list cannot change under the loop.
  for (AutomationSession* session : control_sessions_) {
    session->SendControlEvent(method, params);
  }
  return !control_sessions_.empty();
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
    const std::string& url,
    bool background) {
  Profile* profile = AutomationProfile();
  if (!profile) {
    return std::nullopt;
  }
  NavigateParams params(profile, GURL(url), ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
  // TODO(magican): open in the lane's own window or tab group (spec O9, A5).
  // Until then a task tab always opens in the background of the last active
  // window, so it never takes the owner's focus; `background` is moot.
  params.disposition = WindowOpenDisposition::kNewBackgroundTab;
  Navigate(&params);
  return TargetFor(params.navigated_or_inserted_contents);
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
      pending_popups_.push_back(
          std::make_unique<PendingPopupWatcher>(this, opener, popup));
    }
    return;
  }
  const TabKey popup_key = popup_tab->GetHandle().raw_value();
  if (registry_.ClaimPopup(opener, popup_key)) {
    Watch(popup_key, popup);
    RecordCurrentSites(popup_key, popup);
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
  // Deletes the watcher, which may be the caller.
  pending_popups_.erase(it);
  const TabKey popup_key = popup_tab->GetHandle().raw_value();
  if (registry_.ClaimPopup(opener, popup_key)) {
    Watch(popup_key, popup);
    RecordCurrentSites(popup_key, popup);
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
