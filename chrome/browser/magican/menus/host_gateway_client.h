// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_HOST_GATEWAY_CLIENT_H_
#define CHROME_BROWSER_MAGICAN_MENUS_HOST_GATEWAY_CLIENT_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/values.h"

// The Ask menus' one HTTP call: POST /host/contextual-assist/open on the
// desktop's loopback host gateway, the call the extension makes
// (contextual_assist_menu.js:149-160). The route moves with Phase 2; the call
// shape stays. The gateway now wants the desktop's per-launch token
// (FIX-desktop-host, host_gateway_auth.rs:12-15), which the browser reads
// from the run directory next to browser.sock.
namespace magican::menus {

// E/config.js:22 and contextual_assist_menu.js:7.
inline constexpr char kContextualAssistOpenUrl[] =
    "http://127.0.0.1:3017/host/contextual-assist/open";
// host_gateway_auth.rs:12-15.
inline constexpr char kHostTokenHeader[] = "x-magician-host-token";
inline constexpr char kHostTokenFileName[] = "host-gateway.token";

// The token file's contents as a header value, or std::nullopt when they
// cannot be one. The desktop writes two simple UUIDs (64 hex characters);
// this accepts 1 to 256 ASCII letters, digits, '-' and '_', after trimming
// surrounding whitespace, so nothing can split the header.
std::optional<std::string> ParseHostToken(std::string_view file_contents);

// Reads the token on a blocking-capable task, then posts `payload` as JSON.
// Logs and drops the request when the run directory is unknown, the token
// is missing, or the gateway answers with an error, as the extension only
// logged (contextual_assist_menu.js:155-160). UI thread.
void PostContextualAssistOpen(base::DictValue payload);

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_HOST_GATEWAY_CLIENT_H_
