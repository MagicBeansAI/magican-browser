// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/setup/setup_shared.h"

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/ref_counted_memory.h"
#include "base/no_destructor.h"
#include "base/uuid.h"
#include "chrome/browser/magican/setup/setup_constants.h"
#include "chrome/browser/magican/setup/setup_resources.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_data_source.h"
#include "services/network/public/mojom/content_security_policy.mojom.h"
#include "ui/base/base_window.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/gfx/geometry/rect.h"
#include "url/gurl.h"

namespace magican::setup {

namespace {
using Grant = os::PermissionGrant;
}  // namespace

Profile* LocalProfile(content::BrowserContext* context) {
  auto* profile = context ? Profile::FromBrowserContext(context) : nullptr;
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord()
             ? profile
             : nullptr;
}

std::string_view Resource(std::string_view path) {
  if (path.empty()) {
    return kSetupHtml;
  }
  if (path == "setup.js") {
    return kSetupJs;
  }
  if (path == "setup.css") {
    return kSetupCss;
  }
  return {};
}

std::string PermissionWord(const os::OsResult<Grant>& grant) {
  if (grant == Grant::kGranted) {
    return "granted";
  }
  if (grant == Grant::kMissing) {
    return "missing";
  }
  return "unknown";
}

const std::string& BrowserRunId() {
  static const base::NoDestructor<std::string> run_id(
      base::Uuid::GenerateRandomV4().AsLowercaseString());
  return *run_id;
}

content::RenderFrameHost* SetupFrame(content::WebUI* web_ui) {
  auto* frame = web_ui->GetWebContents()->GetPrimaryMainFrame();
  return frame && frame->GetLastCommittedURL() == GURL(kSetupUrl) ? frame
                                                                  : nullptr;
}

// The checklist's primary main frame on kSetupUrl with any fragment, as
// the #runtime screen is.
content::RenderFrameHost* SetupDocumentFrame(content::WebUI* web_ui) {
  auto* frame = web_ui->GetWebContents()->GetPrimaryMainFrame();
  return frame && frame == web_ui->GetRenderFrameHost() &&
                 frame->GetLastCommittedURL().GetWithoutRef() == GURL(kSetupUrl)
             ? frame
             : nullptr;
}

// The three built-in resources on `host`, with the setup pages' CSP. The
// runtime pages read nothing over the network themselves: every read goes
// through the browser (connect-src 'none').
void AddSetupSource(Profile* profile, const char* host) {
  auto* source = content::WebUIDataSource::CreateAndAdd(profile, host);
  source->SetRequestFilter(
      base::BindRepeating(
          [](const std::string& path) { return !Resource(path).empty(); }),
      base::BindRepeating([](const std::string& path,
                             content::WebUIDataSource::GotDataCallback reply) {
        std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
            std::string(Resource(path))));
      }));
  // Svelte instantiates its compiled templates through innerHTML. Scripts
  // come from the three built-in resources on this dedicated WebUI origin.
  source->DisableTrustedTypesCSP();
  using Directive = network::mojom::CSPDirectiveName;
  source->OverrideContentSecurityPolicy(Directive::ScriptSrc,
                                        "script-src 'self';");
  source->OverrideContentSecurityPolicy(Directive::ConnectSrc,
                                        "connect-src 'none';");
  source->OverrideContentSecurityPolicy(Directive::FrameSrc,
                                        "frame-src 'none';");
}

bool HasSetupResources() {
  return !kSetupJs.empty();
}

void ShowSetupWindow(Profile* profile) {
  if (!LocalProfile(profile)) {
    return;
  }
  auto* collection = ProfileBrowserCollection::GetForProfile(profile);
  bool found = false;
  collection->ForEach([&found](BrowserWindowInterface* window) {
    auto* tabs = window->GetTabStripModel();
    for (int index = 0; tabs && index < tabs->count(); ++index) {
      auto* tab = tabs->GetWebContentsAt(index);
      if (tab->GetLastCommittedURL() == GURL(kSetupUrl) ||
          tab->GetVisibleURL() == GURL(kSetupUrl) ||
          tab->GetVisibleURL() == GURL(kSetupAlias)) {
        tabs->ActivateTabAt(index);
        window->GetWindow()->Show();
        window->GetWindow()->Activate();
        found = true;
        return false;
      }
    }
    return true;
  });
  if (found) {
    return;
  }
  BrowserWindowCreateParams params(BrowserWindowInterface::TYPE_POPUP, profile,
                                   /*from_user_gesture=*/true);
  params.initial_bounds = gfx::Rect(860, 760);
  auto* window = CreateBrowserWindow(std::move(params));
  NavigateParams navigate(window, GURL(kSetupUrl),
                          ui::PAGE_TRANSITION_AUTO_BOOKMARK);
  navigate.disposition = WindowOpenDisposition::kNewForegroundTab;
  navigate.window_action = NavigateParams::WindowAction::kShowWindow;
  Navigate(&navigate);
}

}  // namespace magican::setup
