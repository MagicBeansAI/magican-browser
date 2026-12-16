// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/private_preview.h"

#include <chrono>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "base/strings/string_number_conversions.h"
#include "crypto/random.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"

namespace magican::live_automation {
namespace {
constexpr char kVersion[] = "liveBrowserPreview.v1";
constexpr char kRehearsalVersion[] = "liveBrowserRehearsal.v1";
constexpr char kUnused[] = "Magican.liveBrowserUnused";
constexpr char kSettled[] = "Magican.liveBrowserSettled";
using Clock = std::chrono::steady_clock;
}  // namespace

PrivatePreview::PrivatePreview(
    std::unique_ptr<automation::AutomationSession> session,
    automation::AutomationSession::SendCancellableCallback writer,
    content::WebContents& tab,
    Scope scope,
    TimePoint deadline,
    ReportObserver::Authority authority,
    bool rehearsal)
    : session_(std::move(session)),
      scope_(scope),
      deadline_(deadline),
      authority_(std::move(authority)),
      document_(tab.GetPrimaryMainFrame()->GetWeakDocumentPtr()),
      token_(base::HexEncodeLower(crypto::RandBytesAsArray<16>())),
      rehearsal_(rehearsal),
      refusal_gate_(scope.owner),
      cancellation_(base::MakeRefCounted<automation::TabOutputCancellation>()),
      privacy_(GetNoAiCancellation(&tab)) {
  if (!session_ || !writer || !authority_) {
    Revoke();
    return;
  }
  session_->SetCancellableSender(std::move(writer));
}

PrivatePreview::~PrivatePreview() {
  Stop();
}

bool PrivatePreview::Current() {
  if (cancellation_->data.IsSet() || !privacy_ || privacy_->data.IsSet() ||
      Clock::now() >= deadline_ ||
      !session_->hello_done() || !session_->has_verified_peer() ||
      session_->lane() || session_->delegated()) {
    return false;
  }
  auto* frame = document_.AsRenderFrameHostIfValid();
  auto* tab = frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
  return tab && !tab->IsBeingDestroyed() && !NoAiTab(tab) &&
         !HasNoAiSiteRule(tab) && tab->GetPrimaryMainFrame() == frame &&
         frame->IsActive() &&
         frame->IsRenderFrameLive() && authority_.Run(*tab, scope_);
}

bool PrivatePreview::Offer() {
  if (offered_ || !Current()) {
    Stop();
    return false;
  }
  offered_ = true;
  const auto remaining = std::chrono::duration_cast<std::chrono::microseconds>(
      deadline_ - Clock::now());
  timer_.Start(FROM_HERE, base::Microseconds(remaining.count()), this,
               &PrivatePreview::Stop);
  base::DictValue params;
  params.Set("session", token_);
  params.Set("capability", rehearsal_ ? kRehearsalVersion : kVersion);
  if (!session_->SendControlEvent("Magican.liveBrowserPreviewOffer", params,
                                  cancellation_)) {
    Stop();
    return false;
  }
  return true;
}

bool PrivatePreview::Send(Scope owner, std::string payload) {
  if (owner != scope_ || !Current() || payload.size() > 1024) {
    return false;
  }
  if (rehearsal_ && reservation_pending_) {
    // A new report would supersede an already journaled reservation.
    // Retire the entire stream and leave the intent for reconciliation.
    return false;
  }
  // Preserve the exact payload bytes, including duplicate keys, until the
  // recipient's strict decoder. Never use BrowserAutomationHost fan-out.
  base::DictValue params;
  params.Set("payload", std::move(payload));
  return session_->SendControlEvent("Magican.liveBrowserPreview", params,
                                    cancellation_);
}

void PrivatePreview::OnMessage(std::string_view frame) {
  if (!offered_ || !Current() || frame.size() > 4096) {
    Stop();
    return;
  }
  auto envelope = base::JSONReader::ReadDict(frame, base::JSON_PARSE_RFC, 4);
  const auto* method = envelope ? envelope->FindString("method") : nullptr;
  const auto* params = envelope ? envelope->FindDict("params") : nullptr;
  // Outer replies have a single canonical spelling. JSONReader by itself
  // silently collapses duplicate fields, including the negotiation token.
  if (!method || !params || envelope->size() != 2 ||
      base::WriteJson(*envelope) != frame) {
    Stop();
    return;
  }
  if (!observer_) {
    const auto* capability = params->FindString("capability");
    const auto* token = params->FindString("session");
    const char* expected_capability =
        rehearsal_ ? kRehearsalVersion : kVersion;
    if (*method != "Magican.liveBrowserPreviewAccept" || params->size() != 2 ||
        !capability || *capability != expected_capability || !token ||
        *token != token_) {
      Stop();
      return;
    }
    auto* tab = content::WebContents::FromRenderFrameHost(
        document_.AsRenderFrameHostIfValid());
    timer_.Stop();
    observer_ = std::make_unique<ReportObserver>(
        *tab, scope_, deadline_, kVersion, token_, authority_,
        base::BindRepeating(&PrivatePreview::Send, base::Unretained(this)),
        base::BindOnce(&PrivatePreview::Revoke, base::Unretained(this)));
    return;
  }
  if (rehearsal_ && *method == "Magican.liveBrowserReserved") {
    const auto* operation = params->FindString("operation");
    const auto* payload = params->FindString("payload");
    const auto* token = params->FindString("session");
    if (params->size() != 3 || !operation || *operation != "1" || !payload ||
        !token || *token != token_ || reservation_pending_ || unused_sent_ ||
        settled_) {
      Stop();
      return;
    }
    // A reservation only records the exact ordinary preview choice. It never
    // authorizes input; the live accessibility hit is still pending.
    if (observer_->Receive(scope_, *payload) !=
        DecisionPreview::Result::kMatched) {
      Stop();
      return;
    }
    reservation_pending_ = true;
    return;
  }
  if (rehearsal_ && *method == kSettled) {
    const auto* operation = params->FindString("operation");
    const auto* token = params->FindString("session");
    if (params->size() != 2 || !operation || *operation != "1" || !token ||
        *token != token_ || !reservation_pending_ || !unused_sent_ || settled_ ||
        !Current() || !observer_->VerifiedMatch() ||
        !refusal_gate_.AcknowledgeSettlement(scope_.owner, 1)) {
      Stop();
      return;
    }
    settled_ = true;
    return;
  }
  const auto* payload = params->FindString("payload");
  if (*method != "Magican.liveBrowserPreviewReply" || params->size() != 1 ||
      !payload) {
    Stop();
    return;
  }
  const auto result = observer_->Receive(scope_, *payload);
  if (rehearsal_ && (reservation_pending_ ||
                     (result != DecisionPreview::Result::kDeclined &&
                      result != DecisionPreview::Result::kStale))) {
    // In rehearsal, an ordinary reply can only refuse or cancel. A match
    // must arrive inside the distinct reservation envelope above.
    Stop();
  }
}

bool PrivatePreview::Active() {
  if (!Current()) {
    Stop();
    return false;
  }
  if (reservation_pending_ && !observer_->MatchCurrent()) {
    Stop();
    return false;
  }
  if (rehearsal_ && reservation_pending_ && !unused_sent_ && observer_ &&
      observer_->VerifiedMatch()) {
    if (!Current() || !observer_->RehearseRefusal(refusal_gate_) ||
        !SendUnused()) {
      Stop();
      return false;
    }
    unused_sent_ = true;
  }
  return true;
}

bool PrivatePreview::VerifiedMatch() {
  return observer_ && Current() && observer_->VerifiedMatch();
}

bool PrivatePreview::Settled() {
  if (!rehearsal_ || !settled_ || !Current() || !observer_ ||
      !observer_->VerifiedMatch()) {
    if (settled_) {
      Stop();
    }
    return false;
  }
  return true;
}

bool PrivatePreview::SendUnused() {
  if (!rehearsal_ || !reservation_pending_ || unused_sent_ || !Current()) {
    return false;
  }
  base::DictValue params;
  params.Set("operation", "1");
  params.Set("session", token_);
  return session_->SendControlEvent(kUnused, params, cancellation_);
}

void PrivatePreview::Revoke() {
  refusal_gate_.Stop();
  cancellation_->data.Set();
}

void PrivatePreview::Stop() {
  timer_.Stop();
  Revoke();
  if (observer_) {
    observer_->Stop();
  }
}

}  // namespace magican::live_automation
