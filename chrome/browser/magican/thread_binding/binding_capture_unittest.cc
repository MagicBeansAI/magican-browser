// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/thread_binding/binding_capture.h"

#include "chrome/common/magican_chrome_untrusted_scheme_for_test.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican {
namespace {

TEST(IsTrustedMagicanTopLevelTest, AcceptsMagicanAndThePackagedOrigin) {
  EXPECT_TRUE(IsTrustedMagicanTopLevel(GURL("magican://side-panel")));
  EXPECT_TRUE(IsTrustedMagicanTopLevel(GURL("magican://thread")));
  EXPECT_TRUE(IsTrustedMagicanTopLevel(
      GURL("chrome-untrusted://magican-app/thread")));
  EXPECT_TRUE(IsTrustedMagicanTopLevel(
      GURL("chrome-untrusted://magican-app/side-panel")));
  EXPECT_TRUE(IsTrustedMagicanTopLevel(
      GURL("chrome-untrusted://magican-app/thread?x=1")));
}

TEST(IsTrustedMagicanTopLevelTest, RejectsLoopbackUserinfoAndOrdinaryPages) {
  [[maybe_unused]] ScopedChromeUntrustedAuthorityForTest
      chrome_untrusted_authority;
  EXPECT_FALSE(
      IsTrustedMagicanTopLevel(GURL("http://127.0.0.1:3002/side-panel")));
  EXPECT_FALSE(IsTrustedMagicanTopLevel(GURL("http://127.0.0.1:3002/thread")));
  EXPECT_FALSE(IsTrustedMagicanTopLevel(GURL("http://localhost:3002/")));
  EXPECT_FALSE(IsTrustedMagicanTopLevel(GURL("http://[::1]:3027/")));
  EXPECT_FALSE(IsTrustedMagicanTopLevel(GURL("https://example.com/thread")));
  EXPECT_FALSE(IsTrustedMagicanTopLevel(GURL("http://example.com/")));
  EXPECT_FALSE(IsTrustedMagicanTopLevel(
      GURL("https://chromewebstore.google.com/detail/x")));
  EXPECT_FALSE(IsTrustedMagicanTopLevel(
      GURL("chrome-untrusted://user@magican-app/thread")));
  EXPECT_FALSE(IsTrustedMagicanTopLevel(
      GURL("chrome-untrusted://user:pass@magican-app/thread")));
  EXPECT_FALSE(IsTrustedMagicanTopLevel(
      GURL("chrome-untrusted://magican-app:443/thread")));
  EXPECT_FALSE(IsTrustedMagicanTopLevel(
      GURL("chrome-untrusted://other-host/thread")));
  EXPECT_FALSE(IsTrustedMagicanTopLevel(GURL()));
}

}  // namespace
}  // namespace magican
