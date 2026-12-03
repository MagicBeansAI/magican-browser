// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETUP_SETUP_SHARED_H_
#define CHROME_BROWSER_MAGICAN_SETUP_SETUP_SHARED_H_

#include <string>
#include <string_view>

#include "chrome/browser/magican/os/permission_status.h"

class Profile;

namespace content {
class BrowserContext;
class RenderFrameHost;
class WebUI;
}  // namespace content

// The parts of the setup checklist that are the same on every platform
// (P7-linux L14): its profile rule, its three built-in resources and their
// CSP, the document and frame checks, the status words and the window.
// Moved out of setup_ui_mac.mm unchanged, so the Linux checklist
// (setup_ui_linux.cc) shares them.
namespace magican::setup {

// The regular, non-Incognito profile behind `context`, or null.
Profile* LocalProfile(content::BrowserContext* context);

// The checklist's three built-in resources by path ("" is the page), or an
// empty view for anything else.
std::string_view Resource(std::string_view path);

// "granted", "missing" or "unknown". Anything else (including a failure such
// as kUnsupported) is "unknown".
std::string PermissionWord(const os::OsResult<os::PermissionGrant>& grant);

// One id per browser run, so a row verified after a relaunch can be told from
// one verified in the same run.
const std::string& BrowserRunId();

// The checklist's primary main frame on kSetupUrl exactly, or null.
content::RenderFrameHost* SetupFrame(content::WebUI* web_ui);

// The same, with any fragment, as the #runtime screen has.
content::RenderFrameHost* SetupDocumentFrame(content::WebUI* web_ui);

// The three built-in resources on `host`, with the setup pages' CSP: no
// network reads from the page (connect-src 'none').
void AddSetupSource(Profile* profile, const char* host);

// Whether the compiled UI bundle supplies the setup scripts.
bool HasSetupResources();

// Shows the checklist: focuses its tab if open, else opens one popup. Declared
// here, not in setup_ui.h, so this target does not include its owner's header.
void ShowSetupWindow(Profile* profile);

}  // namespace magican::setup

#endif  // CHROME_BROWSER_MAGICAN_SETUP_SETUP_SHARED_H_
