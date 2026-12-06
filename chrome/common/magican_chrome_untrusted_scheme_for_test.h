// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_COMMON_MAGICAN_CHROME_UNTRUSTED_SCHEME_FOR_TEST_H_
#define CHROME_COMMON_MAGICAN_CHROME_UNTRUSTED_SCHEME_FOR_TEST_H_

#include "url/url_util.h"

namespace magican {

// The browser registers chrome-untrusted as SCHEME_WITH_HOST
// (content/common/url_schemes.cc). That canonicalizer drops username,
// password, and port, so GURL("chrome-untrusted://user@magican-app/thread")
// is the packaged URL and has_username() / has_port() are false. These
// checks already reject those components when the scheme keeps them. This
// scope parses chrome-untrusted with userinfo and a port for the assertion
// only. The destructor restores the browser registration.
class ScopedChromeUntrustedAuthorityForTest {
 public:
  ScopedChromeUntrustedAuthorityForTest() {
    url::ClearSchemesForTests();
    url::AddStandardScheme("chrome-untrusted",
                           url::SCHEME_WITH_HOST_PORT_AND_USER_INFORMATION);
    url::AddStandardScheme("chrome", url::SCHEME_WITH_HOST);
  }

  ScopedChromeUntrustedAuthorityForTest(
      const ScopedChromeUntrustedAuthorityForTest&) = delete;
  ScopedChromeUntrustedAuthorityForTest& operator=(
      const ScopedChromeUntrustedAuthorityForTest&) = delete;

 private:
  // Constructed first, which unlocks the registry the unit-test suite locks.
  url::ScopedSchemeRegistryForTests registry_;
};

}  // namespace magican

#endif  // CHROME_COMMON_MAGICAN_CHROME_UNTRUSTED_SCHEME_FOR_TEST_H_
