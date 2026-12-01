// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/url_policy.h"

#include <algorithm>
#include <array>
#include <string_view>

#include "base/strings/string_util.h"
#include "content/public/common/url_constants.h"
#include "net/base/url_util.h"
#include "url/gurl.h"
#include "url/origin.h"
#include "url/url_constants.h"

namespace magican::automation {

namespace {

// The Web Store refuses extension scripting (ExtensionsClient::IsScriptableURL)
// and so refused chrome.debugger.
bool IsWebStore(const GURL& url) {
  if (url.host() == "chromewebstore.google.com") {
    return true;
  }
  return url.host() == "chrome.google.com" &&
         base::StartsWith(url.path(), "/webstore");
}

bool IsAllowedWebUrl(const GURL& url) {
  if (!url.SchemeIsHTTPOrHTTPS() && !url.SchemeIsWSOrWSS() &&
      !url.SchemeIs(url::kDataScheme)) {
    return false;
  }
  return !IsWebStore(url);
}

}  // namespace

bool MayAttachToURL(const GURL& url, bool is_webui) {
  if (is_webui) {
    return false;
  }
  // A frame that has not committed anything yet.
  if (url.is_empty()) {
    return true;
  }
  // GURL::spec() on an invalid URL is fatal outside official builds, and
  // nothing invalid is worth attaching to.
  if (!url.is_valid()) {
    return false;
  }
  // debugger_api.cc:201-208: blank pages and the error page are fine.
  if (url.spec() == "about:" || url.IsAboutBlank() ||
      url.IsAboutSrcdoc() || url.spec() == content::kUnreachableWebDataURL) {
    return true;
  }
  // debugger_api.cc:214-217: a blob is judged by the origin that made it.
  if (url.SchemeIsBlob()) {
    const url::Origin origin = url::Origin::Create(url);
    return !origin.opaque() && IsAllowedWebUrl(origin.GetURL());
  }
  // Nested URLs (filesystem:) must pass for the inner URL too
  // (debugger_api.cc:273-279).
  if (url.SchemeIsFileSystem()) {
    return url.inner_url() && IsAllowedWebUrl(*url.inner_url());
  }
  // view-source: is a WebUI-hosted view of another page.
  if (url.SchemeIs(content::kViewSourceScheme)) {
    return false;
  }
  // chrome://, chrome-untrusted://, devtools://, chrome-extension://,
  // chrome-search://, file:// and every other scheme fall out here.
  return IsAllowedWebUrl(url);
}

bool IsMagicianUiUrl(const GURL& url, const GURL& ui_origin) {
  if (IsMagicianUiUrl(url)) {
    return true;
  }
  // GetMagicanUiOrigin's acceptance rules, exactly
  // (chrome_content_browser_client.cc:947-951).
  if (!ui_origin.is_valid() || !ui_origin.SchemeIsHTTPOrHTTPS() ||
      (ui_origin.host() != "127.0.0.1" && ui_origin.host() != "localhost") ||
      ui_origin.has_username() || ui_origin.has_password() ||
      ui_origin.path() != "/" || ui_origin.has_query() || ui_origin.has_ref()) {
    return false;
  }
  return url.is_valid() && url::Origin::Create(url).IsSameOriginWith(
                               url::Origin::Create(ui_origin));
}

bool IsMagicianUiUrl(const GURL& url) {
  static constexpr auto kMagicianLoopbackPorts =
      std::to_array<int>({3002, 3003, 3013, 3017, 3027});
  if (url.SchemeIs("magican")) {
    return true;
  }
  return url.SchemeIsHTTPOrHTTPS() && net::IsLocalhost(url) &&
         std::ranges::contains(kMagicianLoopbackPorts, url.EffectiveIntPort());
}

}  // namespace magican::automation
