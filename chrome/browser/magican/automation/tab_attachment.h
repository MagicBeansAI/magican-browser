// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_TAB_ATTACHMENT_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_TAB_ATTACHMENT_H_

#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "chrome/browser/magican/automation/automation_session.h"
#include "content/public/browser/devtools_agent_host_client.h"

namespace content {
class DevToolsAgentHost;
class RenderFrameHost;
}  // namespace content

namespace magican::automation {

// One restricted DevTools client on one tab: the in-process stand-in for
// chrome.debugger's ExtensionDevToolsClientHost
// (chrome/browser/extensions/api/debugger/debugger_api.cc:577-628). It is
// untrusted, may not touch local files, refuses privileged URLs, and has no
// infobar. Spec §5. UI thread.
class TabAttachment : public TabChannel,
                      public content::DevToolsAgentHostClient {
 public:
  // Attaches to `agent_host`. Null if the host refused the client.
  // `on_destroyed`, if any, runs when an attachment that was made goes away.
  static std::unique_ptr<TabAttachment> Create(
      scoped_refptr<content::DevToolsAgentHost> agent_host,
      TabChannelClient* client,
      base::OnceClosure on_destroyed = base::OnceClosure());

  TabAttachment(const TabAttachment&) = delete;
  TabAttachment& operator=(const TabAttachment&) = delete;
  ~TabAttachment() override;

  // TabChannel:
  void Send(std::string message) override;
  void SendWithPointerReleaseWitness(std::string message,
                                     int wire_id,
                                     base::UnguessableToken token) override;
  void SendWithTapeInputWitness(std::string message,
                                int wire_id,
                                base::UnguessableToken token) override;

  // content::DevToolsAgentHostClient:
  void DispatchProtocolMessage(content::DevToolsAgentHost* agent_host,
                               base::span<const uint8_t> message) override;
  void AgentHostClosed(content::DevToolsAgentHost* agent_host) override;
  bool MayAttachToURL(const GURL& url, bool is_webui) override;
  bool MayAttachToRenderFrameHost(
      content::RenderFrameHost* render_frame_host) override;
  bool IsTrusted() override;
  base::UnguessableToken TakePointerReleaseWitnessToken(int call_id) override;
  base::UnguessableToken TakeTapeInputWitnessToken(int call_id) override;
  bool MayReadLocalFiles() override;
  bool MayWriteLocalFiles() override;
  std::optional<url::Origin> GetNavigationInitiatorOrigin() override;
  std::string GetTypeForMetrics() override;
  AttachmentSource GetAttachmentSource() override;

 private:
  TabAttachment(scoped_refptr<content::DevToolsAgentHost> agent_host,
                TabChannelClient* client);

  scoped_refptr<content::DevToolsAgentHost> agent_host_;
  const raw_ptr<TabChannelClient> client_;
  // Set once detaching starts; content's last messages are not forwarded.
  bool detaching_ = false;
  std::optional<std::pair<int, base::UnguessableToken>>
      pointer_release_witness_;
  std::optional<std::pair<int, base::UnguessableToken>> tape_input_witness_;
  base::OnceClosure on_destroyed_;
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_TAB_ATTACHMENT_H_
