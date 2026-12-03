// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/url_policy.h"

#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::automation {
namespace {

TEST(MagicanUrlPolicyTest, WebPagesAreAllowed) {
  for (const char* url :
       {"https://example.com/", "http://127.0.0.1:8080/x", "about:blank",
        "data:text/html,hi", "blob:https://example.com/0f0e-1234", ""}) {
    EXPECT_TRUE(MayAttachToURL(GURL(url), /*is_webui=*/false)) << url;
  }
}

TEST(MagicanUrlPolicyTest, PrivilegedAndLocalPagesAreRefused) {
  for (const char* url :
       {"chrome://settings", "chrome-untrusted://terminal/",
        "devtools://devtools/bundled/inspector.html",
        "chrome-extension://abcdefghijklmnopabcdefghijklmnop/page.html",
        "chrome-search://local-ntp/", "file:///etc/hosts",
        "view-source:https://example.com/",
        "https://chromewebstore.google.com/detail/x",
        "https://chrome.google.com/webstore/detail/x",
        "javascript:alert(1)"}) {
    EXPECT_FALSE(MayAttachToURL(GURL(url), /*is_webui=*/false)) << url;
  }
}

TEST(MagicanUrlPolicyTest, InvalidUrlsAreRefused) {
  for (const char* url :
       {"example.com", "https://example.com:99999", "http://"}) {
    EXPECT_FALSE(GURL(url).is_valid()) << url;
    if (GURL(url).is_empty()) {
      // A schemeless string parses to an empty GURL; CreateTarget refuses it
      // before the policy sees it.
      continue;
    }
    EXPECT_FALSE(MayAttachToURL(GURL(url), /*is_webui=*/false)) << url;
  }
  // GURL removes the space, so the policy only sees https://example.com/.
  // CreateTarget refuses the raw string before it builds a GURL.
  EXPECT_TRUE(GURL("https://exa mple.com").is_valid());
  EXPECT_TRUE(
      MayAttachToURL(GURL("https://exa mple.com"), /*is_webui=*/false));
}

TEST(MagicanUrlPolicyTest, WebUiIsRefusedWhateverTheUrl) {
  EXPECT_FALSE(MayAttachToURL(GURL("https://example.com/"), /*is_webui=*/true));
}

TEST(MagicanUrlPolicyTest, OrdinaryGoogleHostsAreAllowed) {
  // Google sign-in must stay reachable; only the Web Store is restricted.
  EXPECT_TRUE(
      MayAttachToURL(GURL("https://accounts.google.com/"), /*is_webui=*/false));
  EXPECT_TRUE(MayAttachToURL(GURL("https://chrome.google.com/other"),
                             /*is_webui=*/false));
}

// Contract v1 §4.6 (amendment 5a).
TEST(MagicanUrlPolicyTest, MagicianUiUrls) {
  EXPECT_TRUE(IsMagicianUiUrl(GURL("http://127.0.0.1:3002/side-panel")));
  EXPECT_TRUE(IsMagicianUiUrl(GURL("http://localhost:3002/")));
  EXPECT_TRUE(IsMagicianUiUrl(GURL("http://127.0.0.1:3003/health")));
  EXPECT_TRUE(IsMagicianUiUrl(GURL("http://127.0.0.1:3017/host")));
  EXPECT_TRUE(IsMagicianUiUrl(GURL("https://127.0.0.1:3013/host")));
  EXPECT_TRUE(IsMagicianUiUrl(GURL("http://[::1]:3027/")));
  EXPECT_TRUE(IsMagicianUiUrl(GURL("magican://side-panel")));
  EXPECT_FALSE(IsMagicianUiUrl(GURL("http://127.0.0.1:8080/")));
  EXPECT_FALSE(IsMagicianUiUrl(GURL("http://127.0.0.1/")));
  EXPECT_FALSE(IsMagicianUiUrl(GURL("https://example.com:3002/")));
}

// Magician's UI moved to another loopback port with --magican-ui-origin.
TEST(MagicanUrlPolicyTest, MagicianUiOnAnotherPort) {
  const GURL ui_origin("http://127.0.0.1:4002");
  EXPECT_TRUE(
      IsMagicianUiUrl(GURL("http://127.0.0.1:4002/side-panel"), ui_origin));
  EXPECT_TRUE(IsMagicianUiUrl(GURL("http://127.0.0.1:3002/"), ui_origin));
  EXPECT_FALSE(IsMagicianUiUrl(GURL("http://127.0.0.1:4003/"), ui_origin));
  // Only a loopback origin counts, as the browser accepts it.
  EXPECT_FALSE(IsMagicianUiUrl(GURL("https://example.com/"),
                               GURL("https://example.com")));
  EXPECT_FALSE(IsMagicianUiUrl(GURL("http://127.0.0.1:4002/"), GURL()));
}

// Codex swap r1, I4: an override the browser rejects (and so falls back to
// 3002 for) does not make its port a Magician page.
TEST(MagicanUrlPolicyTest, RejectedUiOverridesAreIgnored) {
  const GURL page("http://localhost:4002/side-panel");
  for (const char* override_value :
       {"http://localhost:4002/side-panel", "http://localhost:4002/?x=1",
        "http://localhost:4002/#frag", "http://user:pw@localhost:4002/",
        "http://[::1]:4002/", "ftp://localhost:4002/"}) {
    EXPECT_FALSE(IsMagicianUiUrl(page, GURL(override_value))) << override_value;
  }
  // 3002 stays refused whatever the override.
  EXPECT_TRUE(IsMagicianUiUrl(GURL("http://localhost:3002/"),
                              GURL("http://localhost:4002/side-panel")));
  // A valid override still counts.
  EXPECT_TRUE(IsMagicianUiUrl(page, GURL("http://localhost:4002/")));
}

}  // namespace
}  // namespace magican::automation
