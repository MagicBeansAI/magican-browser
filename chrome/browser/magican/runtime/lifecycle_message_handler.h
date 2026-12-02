// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_MESSAGE_HANDLER_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_MESSAGE_HANDLER_H_

#include <string>
#include <vector>

#include "base/containers/span.h"
#include "base/memory/weak_ptr.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/lifecycle_commands.h"
#include "chrome/browser/magican/runtime/port_check.h"
#include "chrome/browser/magican/runtime/runtime_lifecycle_service.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "url/origin.h"

class GURL;

namespace content {
class RenderFrameHost;
}  // namespace content

namespace magican::runtime {

// The message the page's `invoke` shim sends:
// chrome.send('magicanInvoke', [callbackId, command, args]).
inline constexpr char kInvokeMessage[] = "magicanInvoke";

// Tauri's event for a start blocked by ports (Settings.svelte:449-450).
inline constexpr char kPortConflictEvent[] = "port-conflict";

// Tauri's event after an uninstall that ran (commands.rs:1549-1550,
// Settings.svelte:428).
inline constexpr char kNeedsSetupEvent[] = "needs-setup";

// The setup commands' events (setup-progress, setup-consent-needed) go to the
// invoking page only. finish_setup closes it (setup.rs:263-267).

// The D1 seam: Tauri `invoke` calls from a Magican WebUI page, answered with
// cr.webUIResponse(callbackId, ok, value). Each page passes its own command
// allowlist. Only the page's own primary main frame is answered. Tauri
// events go to the page with cr.webUIListenerCallback.
//
// The handler keeps the page's last port check, from check_ports or from a
// start's `port-conflict`. free_ports names ports and may only signal the
// pids this check found on them (D6 = B), and spends it. Every
// state-changing command needs a click, except the one start_container a
// click-spending free_ports grants (StartContinuation).
class LifecycleMessageHandler : public content::WebUIMessageHandler {
 public:
  LifecycleMessageHandler(const GURL& page_url,
                          base::span<const LifecycleCommand> allowed);
  LifecycleMessageHandler(const LifecycleMessageHandler&) = delete;
  LifecycleMessageHandler& operator=(const LifecycleMessageHandler&) = delete;
  ~LifecycleMessageHandler() override;

  // content::WebUIMessageHandler:
  void RegisterMessages() override;
  void OnJavascriptDisallowed() override;

 private:
  void HandleInvoke(const base::ListValue& args);
  void HandleFinishSetup(const base::Value& callback_id,
                         const base::Value* args);
  void OnResult(base::Value callback_id, RuntimeLifecycleService::Reply reply);
  // free_ports' answer may grant the start continuation (X1 r1 I4).
  void OnFreePortsResult(base::Value callback_id,
                         RuntimeLifecycleService::Reply reply);
  // uninstall's answer, after `needs-setup` when it ran.
  void OnUninstallResult(base::Value callback_id,
                         RuntimeLifecycleService::Reply reply);
  void OnSetupEvent(std::string event, base::Value payload);
  content::RenderFrameHost* PageFrame();

  const url::Origin page_origin_;
  const std::vector<LifecycleCommand> allowed_;
  PortConflicts last_port_check_;
  // Settings' free_ports then start_container (X1 r1 I4).
  StartContinuation start_continuation_;
  base::WeakPtrFactory<LifecycleMessageHandler> weak_factory_{this};
};

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_MESSAGE_HANDLER_H_
