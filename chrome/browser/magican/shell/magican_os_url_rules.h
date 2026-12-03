// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_OS_URL_RULES_H_
#define CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_OS_URL_RULES_H_

#include "url/gurl.h"

// The pure part of routing a magican: URL the OS hands the browser (P7-linux
// L12, plans/work/out/design-C1impl-p7-linux.md §1). On Linux that is argv
// from the .desktop file's %U or its Actions, passed on by ProcessSingleton.
// The router that acts on it is magican_os_url.h.
namespace magican::shell {

// The .desktop file's Quick Automate action opens this.
inline constexpr char kQuickAutomateUrl[] = "magican://quick-automate";

enum class OsUrlRoute {
  // Not a magican: URL at all.
  kNotMagican,
  // A magican: URL that cannot be routed (it does not parse).
  kInvalid,
  // A Desktop action (the Tauri app's connect and Android observation
  // links). Linux has no desktop app to forward it to.
  kDesktopLink,
  // magican://quick-automate or magican:///quick-automate, with no query or
  // fragment: show the quick box.
  kQuickAutomate,
  // A link to /attention or /approvals: the attention window.
  kAttention,
  // Any other UI path (home, settings, a thread): a browser tab.
  kUiTab,
};

// Pure, unit-tested. Does not recognise an Edge enrollment link: that is the
// router's first check (edge::RouteEdgeEnrollmentFromOs), and such a link is
// never opened as a tab.
OsUrlRoute ClassifyOsUrl(const GURL& url);

// Pure, unit-tested: whether the shell (the tray's quick box and attention
// window, bound to one profile) may show what a launch asked for. It may when
// either side names no profile yet, or both name the same one. The pointers
// are only compared.
bool ShellCanServeLaunchProfile(const void* shell_profile,
                                const void* launch_profile);

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_OS_URL_RULES_H_
