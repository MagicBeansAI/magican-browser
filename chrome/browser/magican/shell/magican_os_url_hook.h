// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_OS_URL_HOOK_H_
#define CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_OS_URL_HOOK_H_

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

using OsUrlRouter = void (*)(const GURL& url, Profile* profile);

// Called by StartupBrowserCreator for every launch, on the UI thread. A
// magican: argument is queued while the browser is still starting
// (`process_startup`, or no router registered yet): the Edge owner and the
// shell do not exist until then. Otherwise it is routed now. Other arguments
// are ignored.
void QueueOsUrlsFromCommandLine(const base::CommandLine& command_line,
                                Profile* profile,
                                bool process_startup);

// Registers the router and routes what was queued, in order, with no profile
// (the last used one is taken). UI thread, once startup has finished.
void SetOsUrlRouterAndFlush(OsUrlRouter router);

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_OS_URL_HOOK_H_
