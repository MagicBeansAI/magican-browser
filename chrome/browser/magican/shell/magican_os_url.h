// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_OS_URL_H_
#define CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_OS_URL_H_

#include "base/memory/weak_ptr.h"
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

// Acts on one URL on the UI thread. `launch_profile` is the profile the launch
// chose and `profile_allowed` is whether Magican's UI may open in it (not a
// private launch, not the profile picker; see magican_os_url_hook.h). In this
// order:
//  1. An Edge enrollment link goes to the Edge owner. If the browser owns
//     Edge it opens the Edge settings page; with no owner the link is dropped
//     (there is no desktop app on Linux to forward it to). It is never opened
//     as a tab, and neither the link nor its secret is logged.
//  2. A Desktop action is dropped with a URL-free log line.
//  3. Nothing below runs unless `profile_allowed` and the profile is still
//     there; otherwise the link is dropped with a URL-free log line, and
//     never opened in another context.
//  4. Quick Automate shows the quick box, if the shell runs on that profile
//     (held until the shell has a profile during startup). Otherwise it opens
//     Home in a tab of that profile.
//  5. /attention and /approvals open the attention window, if the shell runs
//     on that profile, else a tab of it.
//  6. Any other UI path (Home, settings, a thread) opens as a tab of that
//     profile, with an opaque initiator, as macOS does for links from
//     outside.
// Anything that is not a magican: URL is ignored.
void RouteOsUrl(const GURL& url,
                base::WeakPtr<Profile> launch_profile,
                bool profile_allowed);

// Registers RouteOsUrl() with the launch hook (magican_os_url_hook.h), routes
// the magican: URLs queued while the browser started, and hands a held
// attention link back as a tab when the shell never got a profile. Called
// once, on the UI thread, from the browser's main parts, after Edge and the
// shell are up and before the process singleton passes on queued launches.
void StartOsUrlRouting();

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_OS_URL_H_
