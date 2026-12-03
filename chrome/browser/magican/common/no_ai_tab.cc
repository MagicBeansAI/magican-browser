// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/common/no_ai_tab.h"

#include <string>
#include <utility>

#include "base/command_line.h"
#include "base/no_destructor.h"
#include "base/notreached.h"
#include "base/values.h"
#include "chrome/browser/magican/automation/url_policy.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "url/gurl.h"

namespace magican {
namespace {

enum class State { kDefault, kEnabled, kSuppressed };

base::RepeatingCallbackList<void(base::WeakPtr<content::WebContents>)>&
Changes() {
  static base::NoDestructor<
      base::RepeatingCallbackList<void(base::WeakPtr<content::WebContents>)>>
      changes;
  return *changes;
}

scoped_refptr<NoAiCancellation>& SnapshotCancellation() {
  static base::NoDestructor<scoped_refptr<NoAiCancellation>> cancellation;
  return *cancellation;
}

std::string SiteKey(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
    return {};
  }
  const auto origin = chrome::ResolveMagicanUiOrigin(
      base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII(
          switches::kMagicanUiOrigin));
  if (automation::IsMagicianUiUrl(url, origin)) {
    return {};
  }
  if (url.HostIsIPAddress()) {
    return std::string(url.host());
  }
  std::string key = net::registry_controlled_domains::GetDomainAndRegistry(
      url, net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES);
  if (key.ends_with('.')) {
    key.pop_back();
  }
  return key;
}

Profile* TabProfile(content::WebContents* contents) {
  return Profile::FromBrowserContext(contents->GetBrowserContext());
}

bool HasSiteRule(content::WebContents* contents, const GURL& url) {
  const std::string key = SiteKey(url);
  Profile* original = TabProfile(contents)->GetOriginalProfile();
  return !key.empty() && original->IsRegularProfile() &&
         original->GetPrefs()->GetList(prefs::kMagicanNoAiSites).contains(key);
}

class NoAiTabState : public content::WebContentsObserver,
                     public content::WebContentsUserData<NoAiTabState> {
 public:
  ~NoAiTabState() override = default;

  State state() const { return state_; }

  void Set(State state) {
    if (state_ == state) {
      return;
    }
    if (cancellation_ &&
        (state == State::kEnabled || state_ == State::kEnabled)) {
      cancellation_->data.Set();
      cancellation_.reset();
    }
    if (state == State::kEnabled && SnapshotCancellation()) {
      SnapshotCancellation()->data.Set();
      SnapshotCancellation().reset();
    }
    state_ = state;
    Changes().Notify(web_contents()->GetWeakPtr());
  }

  scoped_refptr<NoAiCancellation> Cancellation() {
    if (!cancellation_) {
      cancellation_ = base::MakeRefCounted<NoAiCancellation>();
      if (state_ == State::kEnabled) {
        cancellation_->data.Set();
      }
    }
    return cancellation_;
  }

  void ApplySiteRule(const GURL& url) {
    if (state_ == State::kDefault && HasSiteRule(web_contents(), url)) {
      Set(State::kEnabled);
    }
  }

 private:
  friend class content::WebContentsUserData<NoAiTabState>;

  explicit NoAiTabState(content::WebContents* contents)
      : content::WebContentsObserver(contents),
        content::WebContentsUserData<NoAiTabState>(*contents) {}

  void ReadyToCommitNavigation(content::NavigationHandle* handle) override {
    if (handle->IsInPrimaryMainFrame()) {
      ApplySiteRule(handle->GetURL());
    }
  }

  void DidFinishNavigation(content::NavigationHandle* handle) override {
    if (handle->IsInPrimaryMainFrame() && handle->HasCommitted()) {
      ApplySiteRule(handle->GetURL());
    }
  }

  State state_ = State::kDefault;
  scoped_refptr<NoAiCancellation> cancellation_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(NoAiTabState);

State GetState(const content::WebContents* contents) {
  const auto* tab =
      contents ? NoAiTabState::FromWebContents(contents) : nullptr;
  return tab ? tab->state() : State::kDefault;
}

void SetState(content::WebContents* contents, State state) {
  NoAiTabState::GetOrCreateForWebContents(contents)->Set(state);
}

}  // namespace

bool NoAiTab(const content::WebContents* contents) {
  return GetState(contents) == State::kEnabled;
}

void SetNoAiTab(content::WebContents* contents, bool enabled) {
  SetState(contents, enabled ? State::kEnabled : State::kSuppressed);
}

void InitializeNoAiTab(content::WebContents* contents) {
  NoAiTabState::GetOrCreateForWebContents(contents)->ApplySiteRule(
      contents->GetLastCommittedURL());
}

scoped_refptr<NoAiCancellation> GetNoAiCancellation(
    content::WebContents* contents) {
  return NoAiTabState::GetOrCreateForWebContents(contents)->Cancellation();
}

scoped_refptr<NoAiCancellation> GetNoAiSnapshotCancellation() {
  auto& cancellation = SnapshotCancellation();
  if (!cancellation) {
    cancellation = base::MakeRefCounted<NoAiCancellation>();
  }
  return cancellation;
}

void InheritNoAiTab(const content::WebContents* opener,
                    content::WebContents* contents) {
  if (NoAiTab(opener)) {
    SetNoAiTab(contents, true);
  }
}

void CopyNoAiTabState(const content::WebContents* old_contents,
                      content::WebContents* new_contents) {
  SetState(new_contents, GetState(old_contents));
}

base::CallbackListSubscription ObserveNoAiTabChanges(NoAiTabChanged callback) {
  return Changes().Add(std::move(callback));
}

std::string_view NoAiTabSessionValue(const content::WebContents* contents) {
  switch (GetState(contents)) {
    case State::kDefault:
      return {};
    case State::kEnabled:
      return "on";
    case State::kSuppressed:
      return "off";
  }
  NOTREACHED();
}

void RestoreNoAiTabSessionValue(content::WebContents* contents,
                                std::string_view value) {
  if (value == "on" || value == "off") {
    SetNoAiTab(contents, value == "on");
  }
}

bool CanChangeNoAiSiteRule(content::WebContents* contents) {
  const auto& url = contents->GetLastCommittedURL();
  return TabProfile(contents)->IsRegularProfile() && !url.has_username() &&
         !url.has_password() && !SiteKey(url).empty();
}

bool HasNoAiSiteRule(content::WebContents* contents) {
  return HasSiteRule(contents, contents->GetLastCommittedURL());
}

bool SetNoAiSiteRule(Profile& profile, const GURL& url, bool enabled) {
  const std::string key = SiteKey(url);
  if (!profile.IsRegularProfile() || key.empty() || url.has_username() ||
      url.has_password()) {
    return false;
  }
  ScopedListPrefUpdate update(profile.GetPrefs(), prefs::kMagicanNoAiSites);
  if (!enabled) {
    update->EraseValue(base::Value(key));
  } else if (!update->contains(key)) {
    update->Append(key);
  }
  return true;
}

void ToggleNoAiSiteRule(content::WebContents* contents) {
  const bool enabled = !HasNoAiSiteRule(contents);
  if (SetNoAiSiteRule(*TabProfile(contents), contents->GetLastCommittedURL(),
                      enabled) &&
      enabled) {
    SetNoAiTab(contents, true);
  }
}

}  // namespace magican
