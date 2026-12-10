// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_MAC_TEST_SUPPORT_H_
#define CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_MAC_TEST_SUPPORT_H_

#include <Security/SecBase.h>

namespace magican::credential {

// Selects a real file Keychain for the named credential store's SecItem calls.
// Admission and item validation still run. The caller owns the test Keychain
// and must reset the override after browser workers have stopped.
void SetKeychainForTesting(SecKeychainRef keychain);

}  // namespace magican::credential

#endif  // CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_MAC_TEST_SUPPORT_H_
