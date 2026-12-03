// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/android_observation/android_observation_ui.h"

#include <stdint.h>

#include <string>
#include <utility>

#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/memory/ref_counted_memory.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/thread_pool.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/android_observation/android_observation_approval.h"
#include "chrome/browser/profiles/profile.h"
#include "content/public/browser/browser_thread.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_data_source.h"
#include "content/public/common/url_constants.h"
#include "url/gurl.h"

namespace magican::android_observation {
namespace {

constexpr char kPlayIntegrity[] = "play_integrity";
constexpr char kOwnerPinned[] = "owner_pinned_private_build";

constexpr std::string_view kHtml = R"HTML(
<!doctype html>
<html lang="en">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Android Observation Approval</title>
<link rel="stylesheet" href="approval.css">
<script src="approval.js" defer></script>
<main>
  <h1>Secure Android observation approval</h1>
  <p id="mode" hidden></p>
  <p id="status" role="status">Loading…</p>
  <dl id="owner" hidden>
    <dt>Desktop identity</dt><dd id="fingerprint"></dd>
    <dt>Owner generation</dt><dd id="generation"></dd>
  </dl>
  <div>
    <button id="approve" hidden>Approve on this Mac</button>
    <button id="cancel" hidden>Cancel</button>
  </div>
</main>
)HTML";

constexpr std::string_view kJs = R"JS(
'use strict';
const byId = (id) => document.getElementById(id);
for (const id of ['approve', 'cancel']) {
  byId(id).addEventListener('click', () => chrome.send(id));
}
window.androidObservationStatus = (state) => {
  byId('mode').textContent = state.trustLabel ?
      `${state.trustLabel} selected in Web Settings.` : '';
  byId('mode').hidden = !state.trustLabel;
  const status = state.message || ({
    none: 'No approval is waiting. Start Android observation in Web Settings.',
    requested: 'Approving lets Magican use this Mac\'s Keychain identity ' +
        'for Android observation. Keychain may ask you to allow access.',
    working: 'Waiting for Keychain…',
    approved: 'Approved. Return to Web Settings to pair the phone.',
    failed: 'The approval did not complete.',
  })[state.phase];
  if (byId('status').textContent !== status) {
    byId('status').textContent = status;
  }
  byId('owner').hidden = state.phase !== 'approved';
  byId('fingerprint').textContent = state.fingerprint || '';
  byId('generation').textContent = state.generation || '';
  byId('approve').hidden = state.phase !== 'requested';
  byId('cancel').hidden = state.phase !== 'requested';
};
chrome.send('status');
window.setInterval(() => chrome.send('status'), 1000);
)JS";

constexpr std::string_view kCss = R"CSS(
:root { color-scheme: light dark; font: 16px system-ui; }
body { margin: 0; background: Canvas; color: CanvasText; }
main { margin: 8vh auto; max-width: 38rem; padding: 0 1.5rem; }
h1 { font-size: 1.75rem; margin-bottom: 1.25rem; }
dd { margin: 0 0 .75rem; overflow-wrap: anywhere; font-family: ui-monospace; }
button { font: inherit; margin: .25rem .25rem .25rem 0; padding: .5rem .75rem; }
)CSS";

enum class Phase { kNone, kRequested, kWorking, kApproved, kFailed };

// UI thread only.
struct ApprovalState {
  Phase phase = Phase::kNone;
  std::string trust_mode;
  std::string message;
  std::string fingerprint;
  uint64_t generation = 0;
};

ApprovalState& State() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  static base::NoDestructor<ApprovalState> state;
  return *state;
}

const char* PhaseName(Phase phase) {
  switch (phase) {
    case Phase::kNone:
      return "none";
    case Phase::kRequested:
      return "requested";
    case Phase::kWorking:
      return "working";
    case Phase::kApproved:
      return "approved";
    case Phase::kFailed:
      return "failed";
  }
}

std::string_view TrustLabel(std::string_view trust_mode) {
  if (trust_mode == kPlayIntegrity) {
    return "Google Play release";
  }
  if (trust_mode == kOwnerPinned) {
    return "Private / self-hosted build";
  }
  return {};
}

base::DictValue StatusDict() {
  const ApprovalState& state = State();
  base::DictValue status;
  status.Set("phase", PhaseName(state.phase));
  status.Set("trustLabel", TrustLabel(state.trust_mode));
  status.Set("message", state.message);
  if (state.phase == Phase::kApproved) {
    status.Set("fingerprint", state.fingerprint);
    status.Set("generation", base::NumberToString(state.generation));
  }
  return status;
}

void FinishApproval(base::expected<ApprovedOwner, std::string> result) {
  ApprovalState& state = State();
  if (state.phase != Phase::kWorking) {
    return;
  }
  if (result.has_value()) {
    state.phase = Phase::kApproved;
    state.message.clear();
    state.fingerprint = std::move(result->identity_fingerprint);
    state.generation = result->owner_generation;
  } else {
    state.phase = Phase::kFailed;
    state.message = std::move(result.error());
  }
}

std::string_view Resource(std::string_view path) {
  if (path.empty()) {
    return kHtml;
  }
  if (path == "approval.js") {
    return kJs;
  }
  if (path == "approval.css") {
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

bool RequestApproval(std::string_view trust_mode) {
  if (TrustLabel(trust_mode).empty()) {
    return false;
  }
  ApprovalState& state = State();
  if (state.phase == Phase::kWorking) {
    return true;
  }
  state = ApprovalState();
  state.phase = Phase::kRequested;
  state.trust_mode = std::string(trust_mode);
  return true;
}

AndroidObservationUI::AndroidObservationUI(content::WebUI* web_ui)
    : content::WebUIController(web_ui) {
  Profile* profile =
      LocalProfile(web_ui->GetWebContents()->GetBrowserContext());
  if (!profile) {
    return;
  }
  auto* source =
      content::WebUIDataSource::CreateAndAdd(profile, kAndroidObservationHost);
  source->SetRequestFilter(
      base::BindRepeating(
          [](const std::string& path) { return !Resource(path).empty(); }),
      base::BindRepeating([](const std::string& path,
                             content::WebUIDataSource::GotDataCallback reply) {
        std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
            std::string(Resource(path))));
      }));
  web_ui->RegisterMessageCallback(
      "status", base::BindRepeating(&AndroidObservationUI::SendStatus,
                                    base::Unretained(this)));
  for (const auto& [name, action] : {std::pair{"approve", Action::kApprove},
                                     std::pair{"cancel", Action::kCancel}}) {
    web_ui->RegisterMessageCallback(
        name, base::BindRepeating(&AndroidObservationUI::HandleAction,
                                  base::Unretained(this), action));
  }
}

AndroidObservationUI::~AndroidObservationUI() = default;

AndroidObservationUIConfig::AndroidObservationUIConfig()
    : content::DefaultWebUIConfig<AndroidObservationUI>(
          content::kChromeUIScheme,
          kAndroidObservationHost) {}

bool AndroidObservationUIConfig::IsWebUIEnabled(
    content::BrowserContext* context) {
  return context && LocalProfile(context);
}

void AndroidObservationUI::SendStatus(const base::ListValue&) {
  const auto* page = web_ui()->GetWebContents()->GetPrimaryMainFrame();
  if (!page || page->GetLastCommittedURL() != GURL(kAndroidObservationUrl)) {
    return;
  }
  web_ui()->CallJavascriptFunctionUnsafe("androidObservationStatus",
                                         StatusDict());
}

void AndroidObservationUI::HandleAction(Action action,
                                        const base::ListValue& args) {
  if (!args.empty()) {
    return;
  }
  auto* frame = web_ui()->GetWebContents()->GetPrimaryMainFrame();
  if (!frame || frame->GetLastCommittedURL() != GURL(kAndroidObservationUrl) ||
      !LocalProfile(web_ui()->GetWebContents()->GetBrowserContext()) ||
      !frame->ConsumeTransientUserActivation()) {
    return;
  }
  ApprovalState& state = State();
  if (state.phase != Phase::kRequested) {
    return;
  }
  switch (action) {
    case Action::kCancel:
      state = ApprovalState();
      state.message = "Cancelled. Nothing was approved.";
      break;
    case Action::kApprove:
      state.phase = Phase::kWorking;
      if (!base::ThreadPool::PostTaskAndReplyWithResult(
              FROM_HERE,
              {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
               base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
              base::BindOnce([] {
                return ApproveAndroidObservation(
                    AppsOwnerAppData(base::GetHomeDir()));
              }),
              base::BindOnce(&FinishApproval))) {
        state.phase = Phase::kFailed;
        state.message = "The approval could not start.";
      }
      break;
  }
  SendStatus(args);
}

}  // namespace magican::android_observation
