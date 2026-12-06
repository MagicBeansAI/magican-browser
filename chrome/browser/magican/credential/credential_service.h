// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_SERVICE_H_

#include "chrome/browser/magican/credential/credential_request.h"

namespace magican::credential {

// macOS and Linux (not ChromeOS). A missing home does not crash. Not gated on
// --magican-native-automation. Does not bind port 3017 or 3018 and does not
// create run/host-gateway.owner.
void MaybeStartCredentialBridge(AppsOwnerHandler apps_owner = {});

}  // namespace magican::credential

#endif  // CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_SERVICE_H_
