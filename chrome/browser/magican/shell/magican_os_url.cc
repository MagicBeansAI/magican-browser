// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_os_url.h"

#include <optional>
#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/memory/weak_ptr.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/magican/edge/edge_browser.h"
#include "chrome/browser/magican/shell/magican_os_url_hook.h"
#include "chrome/browser/magican/shell/magican_os_url_rules.h"
#include "chrome/browser/magican/shell/magican_shell_controller.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/common/url_constants.h"
#include "content/public/browser/browser_thread.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::shell {

namespace {

// Open App lands on Home (the tray's Open App does the same).
constexpr char kHomeUrl[] = "magican://home";

// Opens `url` in a new foreground tab, browser-initiated so the magican://
// alias resolves to the UI origin. `untrusted` gives it an opaque initiator,
// as the startup tabs do for a launch from outside. UI thread.
void OpenTabNow(base::WeakPtr<Profile> profile_weak,
                bool profile_given,
                GURL url,
                bool untrusted) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  // The caller's profile if it was given (and is still there), else the last
  // used one if it is loaded. With neither, the open is dropped.
  Profile* profile = profile_given
                         ? profile_weak.get()
                         : ProfileManager::GetLastUsedProfileIfLoaded();
  if (!profile) {
    return;
  }
  profile = profile->GetOriginalProfile();
  NavigateParams params(profile, url, ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
  if (untrusted) {
    params.initiator_origin = url::Origin();
  }
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  ::Navigate(&params);
}

// Posted, so a window the current launch is still creating exists by then.
void OpenTab(Profile* profile, const GURL& url, bool untrusted) {
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&OpenTabNow,
                     profile ? profile->GetWeakPtr() : base::WeakPtr<Profile>(),
                     profile != nullptr, url, untrusted));
}

}  // namespace

void RouteOsUrl(const GURL& url,
                base::WeakPtr<Profile> launch_profile,
                bool profile_allowed) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (!url.SchemeIs(chrome::kMagicanScheme)) {
    return;
  }
  // First: a one-time enrollment link. The owner decides; the link is
  // consumed here and never becomes a tab. It names no launch profile.
  if (edge::RouteEdgeEnrollmentFromOs(
          url, base::BindOnce([](bool browser_owned, Profile* selected) {
            if (browser_owned) {
              OpenTab(selected, GURL(edge::kEdgeSettingsUrl),
                      /*untrusted=*/false);
            } else {
              // Never the link: it holds a one-time secret.
              LOG(WARNING) << "Magican: dropped an Edge enrollment link; "
                              "this browser does not own Edge and Linux has "
                              "no desktop app to forward it to";
            }
          }))) {
    return;
  }
  const OsUrlRoute route = ClassifyOsUrl(url);
  switch (route) {
    case OsUrlRoute::kNotMagican:
    case OsUrlRoute::kInvalid:
      return;
    case OsUrlRoute::kDesktopLink:
      LOG(WARNING) << "Magican: dropped a desktop link; Linux has no "
                      "desktop app";
      return;
    case OsUrlRoute::kQuickAutomate:
    case OsUrlRoute::kAttention:
    case OsUrlRoute::kUiTab:
      break;
  }
  // The rest opens Magican's UI in a profile. A launch that may not use the
  // regular profile (a private launch, the profile picker) gets nothing, and
  // so does one whose profile has gone since it was queued.
  Profile* profile = profile_allowed ? launch_profile.get() : nullptr;
  if (!profile) {
    LOG(WARNING) << "Magican: dropped a magican: link; this launch has no "
                    "profile Magican's UI may open in";
    return;
  }
  profile = profile->GetOriginalProfile();
  switch (route) {
    case OsUrlRoute::kQuickAutomate:
      if (!ShowQuickAutomate(profile)) {
        OpenTab(profile, GURL(kHomeUrl), /*untrusted=*/true);
      }
      return;
    case OsUrlRoute::kAttention:
      if (!OpenAttentionDeepLink(url, profile)) {
        OpenTab(profile, url, /*untrusted=*/true);
      }
      return;
    case OsUrlRoute::kUiTab:
      OpenTab(profile, url, /*untrusted=*/true);
      return;
    case OsUrlRoute::kNotMagican:
    case OsUrlRoute::kInvalid:
    case OsUrlRoute::kDesktopLink:
      return;
  }
}

void StartOsUrlRouting() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  SetOsUrlRouterAndFlush(&RouteOsUrl);
  if (std::optional<GURL> held = OnBrowserStartupComplete()) {
    OpenTab(nullptr, *held, /*untrusted=*/true);
  }
}

}  // namespace magican::shell
