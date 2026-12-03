// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/common/no_ai_tab.h"

#include <string>
#include <utility>

#include "base/no_destructor.h"
#include "base/values.h"
#include "chrome/browser/profiles/profile.h"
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

std::string SiteKey(const GURL& url) {
  if (!url.SchemeIsHTTPOrHTTPS()) {
    return {};
  }
  if (url.HostIsIPAddress()) {
    return std::string(url.host());
  }
  return net::registry_controlled_domains::GetDomainAndRegistry(
      url, net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES);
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
}

void RestoreNoAiTabSessionValue(content::WebContents* contents,
                                std::string_view value) {
  if (value == "on" || value == "off") {
    SetNoAiTab(contents, value == "on");
  }
}

bool CanChangeNoAiSiteRule(content::WebContents* contents) {
  return TabProfile(contents)->IsRegularProfile() &&
         !SiteKey(contents->GetLastCommittedURL()).empty();
}

bool HasNoAiSiteRule(content::WebContents* contents) {
  return HasSiteRule(contents, contents->GetLastCommittedURL());
}

void ToggleNoAiSiteRule(content::WebContents* contents) {
  if (!CanChangeNoAiSiteRule(contents)) {
    return;
  }
  const std::string key = SiteKey(contents->GetLastCommittedURL());
  if (HasNoAiSiteRule(contents)) {
    ScopedListPrefUpdate update(TabProfile(contents)->GetPrefs(),
                                prefs::kMagicanNoAiSites);
    update->EraseValue(base::Value(key));
    return;
  }
  {
    ScopedListPrefUpdate update(TabProfile(contents)->GetPrefs(),
                                prefs::kMagicanNoAiSites);
    update->Append(key);
  }
  SetNoAiTab(contents, true);
}

}  // namespace magican
