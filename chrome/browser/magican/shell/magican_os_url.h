// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_OS_URL_H_
#define CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_OS_URL_H_

#include "url/gurl.h"

class Profile;

// Routing for the magican: URLs the OS hands the browser (P7-linux L12,
// plans/work/out/design-C1impl-p7-linux.md §1). Linux only: macOS has its own
// handler in AppController (-application:openURLs:) and keeps it.
//
// The .desktop file passes the URL as an argument (%U, or an Action's
// Exec), and ProcessSingleton passes it on to a running browser.
// StartupBrowserCreator hands every launch's arguments to the hook in
// magican_os_url_hook.h, which queues them until StartOsUrlRouting().
namespace magican::shell {

// Acts on one URL on the UI thread, in this order:
//  1. An Edge enrollment link goes to the Edge owner. If the browser owns
//     Edge it opens the Edge settings page; with no owner the link is dropped
//     (there is no desktop app on Linux to forward it to). It is never opened
//     as a tab, and neither the link nor its secret is logged.
//  2. Quick Automate shows the quick box (held until the shell has a profile
//     during startup). With the shell off it opens Home in a tab.
//  3. /attention and /approvals open the attention window, or a tab when the
//     shell cannot.
//  4. A Desktop action is dropped with a URL-free log line.
//  5. Any other UI path (Home, settings, a thread) opens as a tab in `profile`
//     (or the last used profile when it is null), with an opaque initiator,
//     as macOS does for links from outside.
// Anything that is not a magican: URL is ignored.
void RouteOsUrl(const GURL& url, Profile* profile);

// Registers RouteOsUrl() with the launch hook (magican_os_url_hook.h), routes
// the magican: URLs queued while the browser started, and hands a held
// attention link back as a tab when the shell never got a profile. Called
// once, on the UI thread, from the browser's main parts, after Edge and the
// shell are up and before the process singleton passes on queued launches.
void StartOsUrlRouting();

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_OS_URL_H_
