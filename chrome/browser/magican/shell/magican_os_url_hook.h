// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_OS_URL_HOOK_H_
#define CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_OS_URL_HOOK_H_

#include "base/memory/weak_ptr.h"
#include "url/gurl.h"

class Profile;

namespace base {
class CommandLine;
}

// The thin seam between StartupBrowserCreator and the OS-URL router
// (magican_os_url.h), P7-linux L12. StartupBrowserCreator sees every launch's
// arguments, but it must not depend on the router's heavy closure (the shell,
// Edge, profiles), so it calls this leaf, and the browser's main parts
// register the router once startup has finished. Linux only.
namespace magican::shell {

// `launch_profile` is the profile this launch chose, and `profile_allowed` is
// whether Magican's UI may open in it: StartupBrowserCreator has applied the
// private-browsing and profile-picker decisions by then. A private launch, or
// one with no profile to use, is not allowed, and the router refuses what
// needs a profile.
using OsUrlRouter = void (*)(const GURL& url,
                             base::WeakPtr<Profile> launch_profile,
                             bool profile_allowed);

// Pure, unit-tested: whether Magican's UI may open in the launch's profile.
// `can_use_profile` is StartupBrowserCreator's own answer (false for the
// profile picker and when Incognito is forced); a launch with no profile, or
// whose profile is off the record (a private or guest launch), never is.
bool OsUrlProfileAllowed(bool can_use_profile,
                         bool has_profile,
                         bool off_the_record);

// Called by StartupBrowserCreator for every launch, once it has chosen the
// launch's profile, on the UI thread. A magican: argument is queued while the
// browser is still starting (`process_startup`, or no router registered
// yet): the Edge owner and the shell do not exist until then. The queued
// entry keeps the launch's profile decision. Otherwise it is routed now.
// Other arguments are ignored.
void QueueOsUrlsFromCommandLine(const base::CommandLine& command_line,
                                base::WeakPtr<Profile> launch_profile,
                                bool profile_allowed,
                                bool process_startup);

// Registers the router and routes what was queued, in order, each with the
// decision it was queued with. UI thread, once startup has finished.
void SetOsUrlRouterAndFlush(OsUrlRouter router);

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_OS_URL_HOOK_H_
