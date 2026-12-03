// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_settings_ui.h"

#include <string>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/ref_counted_memory.h"
#include "base/values.h"
#include "chrome/browser/magican/edge/edge_browser.h"
#include "chrome/browser/profiles/profile.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_data_source.h"
#include "content/public/common/url_constants.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"

namespace magican::edge {
namespace {

constexpr std::string_view kHtml = R"HTML(
<!doctype html>
<html lang="en">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Edge Settings</title>
<link rel="stylesheet" href="edge.css">
<script src="edge.js" defer></script>
<main>
  <h1>Edge Settings</h1>
  <p id="origin" hidden></p>
  <p id="status" role="status">Loading Edge status…</p>
  <div>
    <button id="retry" hidden>Retry Keychain access</button>
    <button id="enroll" hidden>Open server Devices</button>
    <button id="confirm" hidden>Confirm enrollment</button>
    <button id="cancel" hidden>Cancel</button>
    <button id="revoke" hidden>Revoke this device</button>
    <button id="iroh" hidden>Use peer-to-peer</button>
    <button id="https" hidden>Use HTTPS</button>
  </div>
</main>
)HTML";

constexpr std::string_view kJs = R"JS(
'use strict';
const byId = (id) => document.getElementById(id);
const buttons = ['retry', 'enroll', 'confirm', 'cancel', 'revoke', 'iroh', 'https'];
for (const id of buttons) {
  byId(id).addEventListener('click', () => chrome.send(id));
}
window.edgeStatus = (state) => {
  byId('origin').textContent = state.origin;
  byId('origin').hidden = !state.origin;
  const status = state.message || (state.connected ? 'Connected' :
      state.enrolled ? 'Enrolled. Waiting for connection.' :
      state.working ? 'Checking Edge…' :
      state.owner ? 'Ready to enroll' : state.browserSelected ?
      'Select a signed-in HTTPS engine for Edge.' :
      'Edge is managed by Magican Desktop.');
  if (byId('status').textContent !== status) {
    byId('status').textContent = status;
  }
  byId('retry').hidden = !state.owner || state.connected || state.pending;
  byId('retry').textContent = state.enrolled ? 'Retry connection' : 'Retry Keychain access';
  byId('enroll').hidden = !state.owner || state.enrolled || state.pending;
  byId('confirm').hidden = !state.pending;
  byId('cancel').hidden = !state.pending;
  byId('revoke').hidden = !state.enrolled;
  const routes = state.advertisedRoutes ?? [];
  byId('iroh').hidden =
      !state.enrolled || state.irohSelected || !routes.includes('peer');
  byId('https').hidden =
      !state.enrolled || !state.irohSelected || !routes.includes('https');
  for (const id of buttons) {
    byId(id).disabled = state.working;
  }
};
chrome.send('status');
window.setInterval(() => chrome.send('status'), 1000);
)JS";

constexpr std::string_view kCss = R"CSS(
:root { color-scheme: light dark; font: 16px system-ui; }
body { margin: 0; background: Canvas; color: CanvasText; }
main { margin: 8vh auto; max-width: 38rem; padding: 0 1.5rem; }
h1 { font-size: 1.75rem; margin-bottom: 1.25rem; }
#origin { overflow-wrap: anywhere; }
button { font: inherit; margin: .25rem .25rem .25rem 0; padding: .5rem .75rem; }
)CSS";

std::string_view Resource(std::string_view path) {
  if (path.empty()) {
    return kHtml;
  }
  if (path == "edge.js") {
    return kJs;
  }
  if (path == "edge.css") {
    return kCss;
  }
  return {};
}

Profile* LocalProfile(content::BrowserContext* context) {
  auto* profile = Profile::FromBrowserContext(context);
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord()
             ? profile
             : nullptr;
}

}  // namespace

EdgeSettingsUI::EdgeSettingsUI(content::WebUI* web_ui)
    : content::WebUIController(web_ui) {
  Profile* profile =
      LocalProfile(web_ui->GetWebContents()->GetBrowserContext());
  if (!profile) {
    return;
  }
  auto* source =
      content::WebUIDataSource::CreateAndAdd(profile, kEdgeSettingsHost);
  source->SetRequestFilter(
      base::BindRepeating(
          [](const std::string& path) { return !Resource(path).empty(); }),
      base::BindRepeating([](const std::string& path,
                             content::WebUIDataSource::GotDataCallback reply) {
        std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
            std::string(Resource(path))));
      }));
  web_ui->RegisterMessageCallback(
      "status",
      base::BindRepeating(&EdgeSettingsUI::SendStatus, base::Unretained(this)));
  for (const auto& [name, action] :
       {std::pair{"retry", Action::kRetry},
        std::pair{"enroll", Action::kEnroll},
        std::pair{"confirm", Action::kConfirm},
        std::pair{"cancel", Action::kCancel},
        std::pair{"revoke", Action::kRevoke}, std::pair{"iroh", Action::kIroh},
        std::pair{"https", Action::kHttps}}) {
    web_ui->RegisterMessageCallback(
        name, base::BindRepeating(&EdgeSettingsUI::HandleAction,
                                  base::Unretained(this), action));
  }
}

EdgeSettingsUIConfig::EdgeSettingsUIConfig()
    : content::DefaultWebUIConfig<EdgeSettingsUI>(content::kChromeUIScheme,
                                                  kEdgeSettingsHost) {}

bool EdgeSettingsUIConfig::IsWebUIEnabled(content::BrowserContext* context) {
  return context && LocalProfile(context);
}

EdgeSettingsUI::~EdgeSettingsUI() = default;

void EdgeSettingsUI::SendStatus(const base::ListValue&) {
  const auto* page = web_ui()->GetWebContents()->GetPrimaryMainFrame();
  if (!page || page->GetLastCommittedURL() != GURL(kEdgeSettingsUrl)) {
    return;
  }
  auto* profile = LocalProfile(web_ui()->GetWebContents()->GetBrowserContext());
  if (profile) {
    web_ui()->CallJavascriptFunctionUnsafe("edgeStatus",
                                           GetPublicEdgeStatus(*profile));
  }
}

void EdgeSettingsUI::HandleAction(Action action, const base::ListValue& args) {
  if (!args.empty()) {
    return;
  }
  auto* contents = web_ui()->GetWebContents();
  auto* frame = contents->GetPrimaryMainFrame();
  if (!frame || frame->GetLastCommittedURL() != GURL(kEdgeSettingsUrl) ||
      !frame->ConsumeTransientUserActivation()) {
    return;
  }
  auto* profile = LocalProfile(web_ui()->GetWebContents()->GetBrowserContext());
  auto* service = profile ? GetEdgeSettingsService(*profile) : nullptr;
  if (!service) {
    return;
  }
  switch (action) {
    case Action::kRetry:
      service->RetryCredentials();
      break;
    case Action::kEnroll: {
      GURL url = service->GetEnrollmentSettingsUrl();
      if (url.is_valid()) {
        contents->OpenURL(
            content::OpenURLParams(url, content::Referrer(),
                                   WindowOpenDisposition::kNewForegroundTab,
                                   ui::PAGE_TRANSITION_AUTO_TOPLEVEL, false),
            {});
      }
      break;
    }
    case Action::kConfirm:
      service->ConfirmEnrollment();
      break;
    case Action::kCancel:
      service->CancelEnrollment();
      break;
    case Action::kRevoke:
      service->RevokeEnrollment();
      break;
    case Action::kIroh:
      if (const auto status = service->GetStatus();
          status.peer_advertised && status.peer_supported) {
        service->SelectIrohTransport();
      }
      break;
    case Action::kHttps:
      if (service->GetStatus().https_advertised) {
        service->SelectHttpsTransport();
      }
      break;
  }
  SendStatus(args);
}

}  // namespace magican::edge
