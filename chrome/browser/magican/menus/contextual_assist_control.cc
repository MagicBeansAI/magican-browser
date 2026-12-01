// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/contextual_assist_control.h"

#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "chrome/browser/magican/menus/contextual_assist_dom.h"
#include "chrome/browser/magican/menus/visible_tab_capture.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "url/gurl.h"

namespace magican::menus {

namespace {

// The `tab` fields the extension's answers carry, read when the request
// arrives (the extension read them from its tabs.query result).
struct TabSnapshot {
  int tab_id = 0;
  int window_id = 0;
  GURL url;
  std::string title;
};

TabSnapshot Snapshot(content::WebContents* contents) {
  TabSnapshot snapshot;
  snapshot.tab_id = sessions::SessionTabHelper::IdForTab(contents).id();
  snapshot.window_id =
      sessions::SessionTabHelper::IdForWindowContainingTab(contents).id();
  snapshot.url = contents->GetLastCommittedURL();
  snapshot.title = base::UTF16ToUTF8(contents->GetTitle());
  return snapshot;
}

// `x || null`.
base::Value StringOrNull(const std::string& value) {
  return value.empty() ? base::Value() : base::Value(value);
}

base::Value UrlOrNull(const GURL& url) {
  return url.is_empty() ? base::Value()
                        : base::Value(url.possibly_invalid_spec());
}

// `first || second || null` over strings.
base::Value FirstNonEmpty(const std::string* first, const std::string& second) {
  if (first && !first->empty()) {
    return base::Value(*first);
  }
  return StringOrNull(second);
}

void SetTabFields(base::DictValue& dict, const TabSnapshot& tab) {
  dict.Set("tabId", tab.tab_id);
  dict.Set("windowId", tab.window_id);
  dict.Set("url", UrlOrNull(tab.url));
  dict.Set("title", StringOrNull(tab.title));
}

// isHttpUrl (contextual_assist_background.js:4-6).
bool IsHttpUrl(const GURL& url) {
  return url.SchemeIsHTTPOrHTTPS();
}

// The extension saw only its own profile's windows, and none off the record
// (it was not allowed in incognito; an incognito window's profile is not
// `profile`).
bool IsProfileWindow(BrowserWindowInterface* window, const Profile* profile) {
  return profile && window && window->GetProfile() == profile;
}

// tabs.query({active: true, lastFocusedWindow: true})
// (contextual_assist_background.js:18-24). The last focused window is what
// the extension asked for, so the first match in activation order is the
// point here, not an accident of ordering.
tabs::TabInterface* LastFocusedActiveTab(const Profile* profile) {
  tabs::TabInterface* found = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation(
      [&found, profile](BrowserWindowInterface* window) {
        if (!IsProfileWindow(window, profile)) {
          return true;
        }
        found = window->GetActiveTabInterface();
        return found == nullptr;
      });
  return found;
}

// chrome.tabs.get(tabId) (contextual_assist_background.js:139-145).
tabs::TabInterface* FindTab(const Profile* profile, int tab_id) {
  for (BrowserWindowInterface* window : GetAllBrowserWindowInterfaces()) {
    if (!IsProfileWindow(window, profile)) {
      continue;
    }
    for (tabs::TabInterface* tab : window->GetAllTabInterfaces()) {
      if (tab && tab->GetContents() &&
          sessions::SessionTabHelper::IdForTab(tab->GetContents()).id() ==
              tab_id) {
        return tab;
      }
    }
  }
  return nullptr;
}

void Answer(ControlResultCallback callback, base::DictValue result) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(std::move(callback), ControlResult(std::move(result))));
}

void OnFramesProbed(ControlResultCallback callback,
                    TabSnapshot tab,
                    bool window_focused,
                    std::vector<base::DictValue> answers) {
  const base::DictValue* best = BestProbe(answers);
  if (best && best->FindBool("eligible").value_or(false)) {
    // contextual_assist_background.js:112-122.
    base::DictValue result = best->Clone();
    result.Set("windowFocused", window_focused);
    result.Set("tabId", tab.tab_id);
    result.Set("windowId", tab.window_id);
    result.Set("tabUrl", UrlOrNull(tab.url));
    result.Set("tabTitle", StringOrNull(tab.title));
    result.Set("title", FirstNonEmpty(best->FindString("title"), tab.title));
    result.Set("url", FirstNonEmpty(best->FindString("url"),
                                    tab.url.is_empty()
                                        ? std::string()
                                        : tab.url.possibly_invalid_spec()));
    std::move(callback).Run(std::move(result));
    return;
  }
  // :125-134.
  base::DictValue result;
  result.Set("ok", true);
  result.Set("eligible", false);
  result.Set("reason", SummarizeIneligible(answers));
  result.Set("windowFocused", window_focused);
  SetTabFields(result, tab);
  std::move(callback).Run(std::move(result));
}

void OnCaptured(ControlResultCallback callback,
                TabSnapshot tab,
                base::expected<std::string, std::string> png_base64) {
  base::DictValue result;
  result.Set("ok", true);
  if (!png_base64.has_value()) {
    // :169-180.
    result.Set("captured", false);
    result.Set("reason", "capture_visible_tab_failed");
    result.Set("error", png_base64.error());
    SetTabFields(result, tab);
    std::move(callback).Run(std::move(result));
    return;
  }
  // :185-196.
  result.Set("captured", true);
  result.Set("captureMode", "chrome_visible_tab");
  result.Set("mimeType", "image/png");
  result.Set("imageB64", std::move(png_base64).value());
  SetTabFields(result, tab);
  // Date.now(): whole milliseconds, a JSON number.
  result.Set("timestamp", static_cast<double>(
                              base::Time::Now().InMillisecondsSinceUnixEpoch()));
  std::move(callback).Run(std::move(result));
}

}  // namespace

void ProbeContextualAssist(Profile* profile, ControlResultCallback callback) {
  tabs::TabInterface* tab = LastFocusedActiveTab(profile);
  if (!tab || !tab->GetContents()) {
    base::DictValue result;
    result.Set("ok", true);
    result.Set("eligible", false);
    result.Set("reason", "no_active_tab");
    Answer(std::move(callback), std::move(result));
    return;
  }
  content::WebContents* contents = tab->GetContents();
  // windowHasFocus (:74-81): whether this browser window has OS focus.
  BrowserWindowInterface* window = tab->GetBrowserWindowInterface();
  const bool window_focused = window && window->IsActive();
  TabSnapshot snapshot = Snapshot(contents);
  if (!IsHttpUrl(snapshot.url)) {
    // :90-101.
    base::DictValue result;
    result.Set("ok", true);
    result.Set("eligible", false);
    result.Set("reason", "unsupported_tab_url");
    result.Set("windowFocused", window_focused);
    SetTabFields(result, snapshot);
    Answer(std::move(callback), std::move(result));
    return;
  }
  ProbeAllFrames(contents,
                 base::BindOnce(&OnFramesProbed, std::move(callback),
                                std::move(snapshot), window_focused));
}

void CaptureContextualAssistTab(Profile* profile,
                                std::optional<int> tab_id,
                                ControlResultCallback callback) {
  tabs::TabInterface* tab = tab_id ? FindTab(profile, *tab_id) : nullptr;
  if (!tab) {
    tab = LastFocusedActiveTab(profile);
  }
  if (!tab || !tab->GetContents()) {
    base::DictValue result;
    result.Set("ok", true);
    result.Set("captured", false);
    result.Set("reason", "no_active_tab");
    Answer(std::move(callback), std::move(result));
    return;
  }
  TabSnapshot snapshot = Snapshot(tab->GetContents());
  if (!IsHttpUrl(snapshot.url)) {
    // :152-162.
    base::DictValue result;
    result.Set("ok", true);
    result.Set("captured", false);
    result.Set("reason", "unsupported_tab_url");
    SetTabFields(result, snapshot);
    Answer(std::move(callback), std::move(result));
    return;
  }
  // captureVisibleTab(tab.windowId) shoots that window's active tab, which
  // need not be `tab` (:166). Kept as it was. Its permission check is on the
  // tab it shoots (tabs_api.cc:2615-2620): with <all_urls> the extension
  // could not capture chrome:// or other browser pages, so neither can this.
  BrowserWindowInterface* window = tab->GetBrowserWindowInterface();
  tabs::TabInterface* visible =
      window ? window->GetActiveTabInterface() : nullptr;
  std::string refusal;
  if (!visible || !visible->GetContents()) {
    refusal = "No active web contents to capture";
  } else if (const GURL& visible_url =
                 visible->GetContents()->GetLastCommittedURL();
             !IsHttpUrl(visible_url) || IsWebstorePage(visible_url)) {
    // The Web Store needs an explicit activeTab grant to be captured
    // (permissions_data.cc:603-632); the extension had none.
    refusal = "Cannot access contents of the page";
  }
  if (!refusal.empty()) {
    base::DictValue result;
    result.Set("ok", true);
    result.Set("captured", false);
    result.Set("reason", "capture_visible_tab_failed");
    result.Set("error", refusal);
    SetTabFields(result, snapshot);
    Answer(std::move(callback), std::move(result));
    return;
  }
  CaptureVisibleTabPng(visible->GetContents(),
                       base::BindOnce(&OnCaptured, std::move(callback),
                                      std::move(snapshot)));
}

}  // namespace magican::menus
