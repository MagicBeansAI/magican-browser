// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/page_signals_host.h"

#include <optional>
#include <string>
#include <utility>

#include "base/notreached.h"
#include "base/time/time.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/signals/ambient_collector.h"
#include "chrome/browser/magican/signals/ambient_script.h"
#include "chrome/browser/magican/signals/page_signals_service.h"
#include "chrome/browser/magican/signals/whatsapp_call_controller.h"
#include "chrome/browser/magican/signals/whatsapp_script.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_provider.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::signals {

namespace {

mojom::WhatsAppApply ToMojom(RingApply decision) {
  switch (decision) {
    case RingApply::kJoin:
      return mojom::WhatsAppApply::kJoin;
    case RingApply::kListen:
      return mojom::WhatsAppApply::kListen;
    case RingApply::kIgnore:
      return mojom::WhatsAppApply::kIgnore;
    case RingApply::kCancel:
      return mojom::WhatsAppApply::kCancel;
    case RingApply::kLeave:
      return mojom::WhatsAppApply::kLeave;
  }
  NOTREACHED();
}

// The committed origin, not one derived from the URL: a sandboxed
// document keeps a WhatsApp URL with an opaque origin.
bool IsWhatsAppDocument(content::RenderFrameHost* document) {
  return IsWhatsAppOrigin(document->GetLastCommittedOrigin());
}

}  // namespace

PageSignalsHost::PageSignalsHost(content::RenderFrameHost* document,
                                 bool ambient,
                                 bool whatsapp)
    : document_(document->GetWeakDocumentPtr()),
      document_id_(NewDocumentId()),
      duties_(ambient, whatsapp) {}

PageSignalsHost::~PageSignalsHost() {
  // Navigation, reload, discard, tab close or a renderer crash: the call
  // this document showed is over, and its token with it
  // (swap-codex-P1signals-r2 #6).
  GetWhatsAppCallController().OnDocumentGone(document_id_);
}

void PageSignalsHost::Start() {
  content::RenderFrameHost* document = BoundPrimaryDocument();
  if (!document || !document->IsRenderFrameLive()) {
    return;
  }
  document->GetRemoteAssociatedInterfaces()->GetInterface(&agent_);
  const bool ambient = duties_.ambient();
  const bool whatsapp = duties_.whatsapp();
  agent_->Start(ambient, whatsapp,
                ambient ? std::string(AmbientScript()) : std::string(),
                whatsapp ? std::string(WhatsAppScript()) : std::string(),
                receiver_.BindNewEndpointAndPassRemote());
}

void PageSignalsHost::ApplyWhatsApp(RingApply decision, int occurrence) {
  if (!agent_.is_bound() || !BoundPrimaryDocument() || occurrence < 1 ||
      occurrence != live_occurrence_) {
    return;
  }
  if (std::optional<RingApply> now =
          duties_.Apply(decision, occurrence, base::TimeTicks::Now())) {
    agent_->ApplyWhatsApp(ToMojom(*now), occurrence);
  }
}

void PageSignalsHost::SetDormancy(bool ambient_dormant,
                                  bool whatsapp_dormant) {
  if (!duties_.SetDormancy(ambient_dormant, whatsapp_dormant)) {
    return;
  }
  // The extension let go of the call watch. The page's script kept
  // running, but its reducer may hold a call the browser never saw (or no
  // longer has a token for), and would not report it again. A restart
  // scans afresh and reports whatever is up as a new call.
  if (agent_.is_bound() && BoundPrimaryDocument()) {
    agent_->RestartWhatsApp();
  }
}

content::RenderFrameHost* PageSignalsHost::BoundPrimaryDocument() {
  content::RenderFrameHost* document = document_.AsRenderFrameHostIfValid();
  if (!document || !document->IsInPrimaryMainFrame()) {
    return nullptr;
  }
  const auto* contents = content::WebContents::FromRenderFrameHost(document);
  return NoAiTab(contents) ? nullptr : document;
}

void PageSignalsHost::AmbientSignal(base::DictValue signal) {
  content::RenderFrameHost* document = BoundPrimaryDocument();
  if (!duties_.ambient() || !document) {
    return;
  }
  // The script names location.href's origin; the document's committed
  // origin must be that same one. An opaque origin (a sandboxed document
  // with an http(s) URL) and non-http(s) origins never report.
  const std::string* origin = signal.FindString("origin");
  if (!origin ||
      !AmbientOriginMatches(document->GetLastCommittedOrigin(), *origin)) {
    return;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(document);
  if (contents) {
    GetAmbientCollector().Enqueue(std::move(signal),
                                  GetNoAiCancellation(contents));
  }
}

void PageSignalsHost::WhatsAppRing(base::DictValue ring) {
  content::RenderFrameHost* document = BoundPrimaryDocument();
  if (!duties_.whatsapp() || !document || !IsWhatsAppDocument(document)) {
    return;
  }
  std::optional<RingMessage> message = RingMessageFromPage(ring);
  if (!message) {
    return;
  }
  // The script counts its calls up; a report about an older one never
  // makes it the live call again.
  if (message->occurrence < live_occurrence_) {
    return;
  }
  if (message->decision == "incoming" || message->decision == "ongoing") {
    live_occurrence_ = message->occurrence;
  }
  GetWhatsAppCallController().OnPageRing(document_id_, *message);
}

void PageSignalsHost::WhatsAppIgnore(int32_t occurrence) {
  content::RenderFrameHost* document = BoundPrimaryDocument();
  if (duties_.whatsapp() && document && IsWhatsAppDocument(document)) {
    GetWhatsAppCallController().OnPageIgnore(document_id_, occurrence);
  }
}

void PageSignalsHost::WhatsAppReady() {
  content::RenderFrameHost* document = BoundPrimaryDocument();
  if (!agent_.is_bound() || !document || !IsWhatsAppDocument(document)) {
    return;
  }
  // A decision that reached this document before its script said it was
  // ready goes to it now, if it is still for the call the page last
  // reported and recent.
  if (std::optional<RingApply> kept =
          duties_.OnWhatsAppReady(live_occurrence_, base::TimeTicks::Now())) {
    agent_->ApplyWhatsApp(ToMojom(*kept), live_occurrence_);
  }
}

}  // namespace magican::signals
