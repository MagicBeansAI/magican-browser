// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/tab_attachment.h"

#include <utility>

#include "base/containers/span.h"
#include "base/strings/string_view_util.h"
#include "chrome/browser/magican/automation/url_policy.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/security_principal.h"
#include "content/public/browser/site_instance.h"
#include "content/public/browser/web_contents.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::automation {

namespace {

// debugger_api.cc:296-318: an embedder frame must not be WebUI or a
// privileged WebContents, and both its URL and its site must be allowed.
bool MayAttachToEmbedder(content::RenderFrameHost* frame) {
  if (frame->GetWebUI()) {
    return false;
  }
  content::WebContents* contents =
      content::WebContents::FromRenderFrameHost(frame);
  if (!contents || contents->IsPrivileged()) {
    return false;
  }
  const GURL site_url =
      frame->GetSiteInstance()->GetSecurityPrincipal().GetDeprecatedSiteURL();
  return MayAttachToURL(frame->GetLastCommittedURL(), /*is_webui=*/false) &&
         MayAttachToURL(site_url, /*is_webui=*/false);
}

}  // namespace

// static
std::unique_ptr<TabAttachment> TabAttachment::Create(
    scoped_refptr<content::DevToolsAgentHost> agent_host,
    TabChannelClient* client,
    base::OnceClosure on_destroyed) {
  if (!agent_host) {
    return nullptr;
  }
  std::unique_ptr<TabAttachment> attachment(
      new TabAttachment(agent_host, client));
  if (!agent_host->AttachClient(attachment.get())) {
    attachment->agent_host_ = nullptr;
    return nullptr;
  }
  attachment->on_destroyed_ = std::move(on_destroyed);
  return attachment;
}

TabAttachment::TabAttachment(
    scoped_refptr<content::DevToolsAgentHost> agent_host,
    TabChannelClient* client)
    : agent_host_(std::move(agent_host)), client_(client) {}

TabAttachment::~TabAttachment() {
  detaching_ = true;
  if (agent_host_) {
    // Content dispatches child detach events to this client during the call.
    agent_host_->DetachClient(this);
  }
  if (on_destroyed_) {
    std::move(on_destroyed_).Run();
  }
}

void TabAttachment::Send(std::string message) {
  if (agent_host_) {
    agent_host_->DispatchProtocolMessage(this, base::as_byte_span(message));
  }
}

void TabAttachment::SendWithPointerReleaseWitness(
    std::string message,
    int wire_id,
    base::UnguessableToken token) {
  pointer_release_witness_.emplace(wire_id, token);
  Send(std::move(message));
}

base::UnguessableToken TabAttachment::TakePointerReleaseWitnessToken(
    int call_id) {
  if (!pointer_release_witness_ || pointer_release_witness_->first != call_id) {
    return {};
  }
  return std::exchange(pointer_release_witness_, std::nullopt)->second;
}

void TabAttachment::SendWithTapeInputWitness(std::string message,
                                             int wire_id,
                                             base::UnguessableToken token) {
  tape_input_witness_.emplace(wire_id, token);
  Send(std::move(message));
}

base::UnguessableToken TabAttachment::TakeTapeInputWitnessToken(int call_id) {
  if (!tape_input_witness_ || tape_input_witness_->first != call_id) {
    return {};
  }
  return std::exchange(tape_input_witness_, std::nullopt)->second;
}

void TabAttachment::DispatchProtocolMessage(
    content::DevToolsAgentHost* agent_host,
    base::span<const uint8_t> message) {
  if (detaching_) {
    return;
  }
  client_->OnTabMessage(this, base::as_string_view(message));
}

void TabAttachment::AgentHostClosed(content::DevToolsAgentHost* agent_host) {
  // The host has already dropped this client; do not detach again.
  agent_host_ = nullptr;
  // The client may destroy `this` inside this call: nothing may follow it.
  client_->OnTabClosed(this);
}

bool TabAttachment::MayAttachToURL(const GURL& url, bool is_webui) {
  return automation::MayAttachToURL(url, is_webui);
}

bool TabAttachment::MayAttachToRenderFrameHost(
    content::RenderFrameHost* render_frame_host) {
  // debugger_api.cc:320-333: every embedder up the chain must pass.
  for (content::RenderFrameHost* frame =
           render_frame_host->GetParentOrOuterDocumentOrEmbedder();
       frame; frame = frame->GetParentOrOuterDocumentOrEmbedder()) {
    if (!MayAttachToEmbedder(frame)) {
      return false;
    }
  }
  // TODO(magican): the extension check also walks the frame's subtree to
  // skip MimeHandlerView guests and refuse PDF processes
  // (debugger_api.cc:335-380). The URL policy already refuses the PDF
  // viewer's chrome-extension:// frame; review before Phase 1 ships.
  return !render_frame_host->GetWebUI() &&
         MayAttachToURL(render_frame_host->GetLastCommittedURL(),
                        /*is_webui=*/false);
}

bool TabAttachment::IsTrusted() {
  // Keeps the browser target and privileged handlers out of reach (spec §0).
  return false;
}

bool TabAttachment::MayReadLocalFiles() {
  return false;
}

bool TabAttachment::MayWriteLocalFiles() {
  // debugger_api.cc:1128.
  return false;
}

std::optional<url::Origin> TabAttachment::GetNavigationInitiatorOrigin() {
  // Page.navigate is treated as renderer-initiated from an opaque origin, so
  // URL-spoof defences apply (spec §5; the extension used its own origin,
  // debugger_api.cc:1133-1138).
  return url::Origin();
}

std::string TabAttachment::GetTypeForMetrics() {
  return "Other";
}


content::DevToolsAgentHostClient::AttachmentSource
TabAttachment::GetAttachmentSource() {
  return AttachmentSource::kEmbedderAutomation;
}

}  // namespace magican::automation
