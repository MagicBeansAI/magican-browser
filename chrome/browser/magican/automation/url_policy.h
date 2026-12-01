// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_URL_POLICY_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_URL_POLICY_H_

class GURL;

namespace magican::automation {

// Whether the restricted client may attach to, list, or let a tab navigate
// to `url`. This copies what chrome.debugger allowed an extension
// (chrome/browser/extensions/api/debugger/debugger_api.cc:197-249 and
// PermissionsData::IsRestrictedUrl), without the //extensions dependency
// (spec §5, SD6). It is an allowlist: web schemes are allowed, and WebUI,
// DevTools, extension pages, local files, the Web Store and anything else
// are refused.
bool MayAttachToURL(const GURL& url, bool is_webui);

// One of Magician's own pages, which "use this tab" may never bind
// (contract v1 §4.6, amendment 5a): a magican:// page, or one of Magician's
// loopback services: 3002 the UI and API (shell_box.rs:136), 3003
// magicutor, 3013 macOS pairing, 3017 the host gateway (desktop_app.rs:443),
// 3027 presence control (host_gateway.rs:29).
bool IsMagicianUiUrl(const GURL& url);
// The same, also refusing `ui_origin`: Magician's UI on another loopback
// port (--magican-ui-origin, development). Only a value the browser itself
// would use counts, by the same rules as GetMagicanUiOrigin
// (chrome_content_browser_client.cc:943-954, X1's URL handler, mirrored
// here because this target cannot depend on it): a valid http(s) URL on
// 127.0.0.1 or localhost, with no user name or password, path "/", no
// query and no fragment. Anything else falls back to 3002 there, so it is
// ignored here.
bool IsMagicianUiUrl(const GURL& url, const GURL& ui_origin);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_URL_POLICY_H_
