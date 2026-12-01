// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/page_signals_host.h"

#include <optional>
#include <string>
#include <utility>

#include "base/notreached.h"
#include "chrome/browser/magican/signals/ambient_collector.h"
#include "chrome/browser/magican/signals/ambient_script.h"
#include "chrome/browser/magican/signals/page_signals_service.h"
#include "chrome/browser/magican/signals/whatsapp_call_controller.h"
#include "chrome/browser/magican/signals/whatsapp_script.h"
#include "content/public/browser/render_frame_host.h"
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

bool IsWhatsAppDocument(content::RenderFrameHost* document) {
  return url::Origin::Create(document->GetLastCommittedURL())
      .IsSameOriginWith(GURL(kWhatsAppOrigin));
}

}  // namespace

PageSignalsHost::PageSignalsHost(content::RenderFrameHost* document,
                                 bool ambient,
                                 bool whatsapp)
    : document_(document->GetWeakDocumentPtr()),
      ambient_(ambient),
      whatsapp_(whatsapp) {}

PageSignalsHost::~PageSignalsHost() = default;

void PageSignalsHost::Start() {
  content::RenderFrameHost* document = BoundPrimaryDocument();
  if (!document || !document->IsRenderFrameLive()) {
    return;
  }
  document->GetRemoteAssociatedInterfaces()->GetInterface(&agent_);
  agent_->Start(ambient_, whatsapp_,
                ambient_ ? std::string(AmbientScript()) : std::string(),
                whatsapp_ ? std::string(WhatsAppScript()) : std::string(),
                receiver_.BindNewEndpointAndPassRemote());
}

void PageSignalsHost::ApplyWhatsApp(RingApply decision) {
  if (whatsapp_ && agent_.is_bound() && BoundPrimaryDocument()) {
    agent_->ApplyWhatsApp(ToMojom(decision));
  }
}

content::RenderFrameHost* PageSignalsHost::BoundPrimaryDocument() {
  content::RenderFrameHost* document = document_.AsRenderFrameHostIfValid();
  if (!document || !document->IsInPrimaryMainFrame()) {
    return nullptr;
  }
  return document;
}

void PageSignalsHost::AmbientSignal(base::DictValue signal) {
  content::RenderFrameHost* document = BoundPrimaryDocument();
  if (!ambient_ || !document) {
    return;
  }
  // The script names location.href's origin; the browser's committed URL
  // for this document must have the same one (same-document navigations
  // keep it). Opaque and non-http(s) documents never report.
  const GURL& url = document->GetLastCommittedURL();
  const std::string* origin = signal.FindString("origin");
  if (!url.SchemeIsHTTPOrHTTPS() || !origin ||
      *origin != url::Origin::Create(url).Serialize()) {
    return;
  }
  GetAmbientCollector().Enqueue(std::move(signal));
}

void PageSignalsHost::WhatsAppRing(base::DictValue ring) {
  content::RenderFrameHost* document = BoundPrimaryDocument();
  if (!whatsapp_ || !document || !IsWhatsAppDocument(document)) {
    return;
  }
  if (std::optional<RingMessage> message = RingMessageFromPage(ring)) {
    GetWhatsAppCallController().OnPageRing(*message);
  }
}

void PageSignalsHost::WhatsAppIgnore() {
  content::RenderFrameHost* document = BoundPrimaryDocument();
  if (whatsapp_ && document && IsWhatsAppDocument(document)) {
    GetWhatsAppCallController().OnPageIgnore();
  }
}

}  // namespace magican::signals
