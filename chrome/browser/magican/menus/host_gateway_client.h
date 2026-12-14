// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_HOST_GATEWAY_CLIENT_H_
#define CHROME_BROWSER_MAGICAN_MENUS_HOST_GATEWAY_CLIENT_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/values.h"

// The Ask menus' HTTP calls on the desktop's loopback host gateway: the
// Assist open the extension makes (contextual_assist_menu.js:149-160), and
// the Draw overlay's status open. The routes move with Phase 2; the call
// shapes stay. The gateway now wants the desktop's per-launch token
// (FIX-desktop-host, host_gateway_auth.rs:12-15). On macOS and Linux the
// browser reads it from the gateway root's run/host-gateway.token.
// browser.sock stays in the automation run directory.
namespace magican::menus {

// E/config.js:22 and contextual_assist_menu.js:7.
inline constexpr char kContextualAssistOpenUrl[] =
    "http://127.0.0.1:3017/host/contextual-assist/open";
// The Draw overlay entry: a working status acquires and presents the
// draw-overlay surface (helpers/desktop_duties.cc dispatches the same
// route to desktop.draw_status; surfaces_mac.mm shows the panel).
inline constexpr char kDrawOverlayStatusUrl[] =
    "http://127.0.0.1:3017/host/overlay/status";
// host_gateway_auth.rs:12-15.
inline constexpr char kHostTokenHeader[] = "x-magician-host-token";
inline constexpr char kHostTokenFileName[] = "host-gateway.token";

// `<gateway root>/run/host-gateway.token`. Empty when `gateway_root` is
// empty. PublishGatewayTokens writes this name and no second token file.
inline base::FilePath HostGatewayTokenPath(
    const base::FilePath& gateway_root) {
  if (gateway_root.empty()) {
    return {};
  }
  return gateway_root.AppendASCII("run").AppendASCII(kHostTokenFileName);
}

// The token file's contents as a header value, or std::nullopt when they
// cannot be one. The desktop writes two simple UUIDs (64 hex characters);
// this accepts 1 to 256 ASCII letters, digits, '-' and '_', after trimming
// surrounding whitespace, so nothing can split the header.
std::optional<std::string> ParseHostToken(std::string_view file_contents);

// True when the gateway token file parses as a header value. The bytes are
// wiped before return. Blocking: call off the UI thread. False off macOS
// and Linux.
bool HostGatewayTokenParses();

// Reads the token on a blocking-capable task, then posts `payload` as JSON.
// On macOS and Linux the file is HostGatewayTokenPath of the gateway root.
// A missing root or token logs and drops. The post stays on :3017.
// UI thread.
void PostContextualAssistOpen(base::DictValue payload);

// "Draw": posts {"status":"working"} to /host/overlay/status so the desktop
// helper acquires and presents the draw-overlay surface. No page, selection
// or tab fields ride along; the overlay is a screen surface. macOS only:
// the surface is the signed helper's panel. A missing token or a down
// gateway logs and drops, the same as the Assist open. UI thread.
void PostDrawOverlayOpen();

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_HOST_GATEWAY_CLIENT_H_
