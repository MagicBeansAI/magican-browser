// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_APPS_OWNER_DISPATCHER_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_APPS_OWNER_DISPATCHER_H_

#include <optional>

#include "base/functional/callback_helpers.h"
#include "chrome/browser/magican/credential/credential_request.h"

namespace magican::apps_owner {

// Registered by the macOS browser. CredentialServer authenticates the peer
// before invoking the handler on a blocking worker.
credential::AppsOwnerHandler CreateAppsOwnerHandler();

class StateDirectory;

// Closing admission is sticky until the signed tombstone has been committed.
// The scoped token serializes retries without reopening admission on failure.
std::optional<base::ScopedClosureRunner> BeginBrowserMacosRevocation();
void RequestBrowserAppsStop();
bool MacosRevocationPending(const StateDirectory& coordination);
bool SetMacosRevocationPending(const StateDirectory& coordination, bool pending);
void CompleteBrowserMacosRevocation();
bool BrowserMacosRevocationPending();
int BrowserMacosActiveActions();

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_APPS_OWNER_DISPATCHER_H_
