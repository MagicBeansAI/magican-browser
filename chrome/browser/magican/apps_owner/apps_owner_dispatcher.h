// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_APPS_OWNER_DISPATCHER_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_APPS_OWNER_DISPATCHER_H_

#include "chrome/browser/magican/credential/credential_request.h"

namespace magican::apps_owner {

// Registered by the macOS browser. CredentialServer authenticates the peer
// before invoking the handler on a blocking worker.
credential::AppsOwnerHandler CreateAppsOwnerHandler();

// The trusted local Settings emergency revoke also stops the currently
// registered typed requests before trying to change durable authority.
void RequestBrowserAppsStop();

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_APPS_OWNER_DISPATCHER_H_
