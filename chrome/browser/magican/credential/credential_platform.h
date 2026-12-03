// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_PLATFORM_H_
#define CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_PLATFORM_H_

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/types/expected.h"
#include "chrome/browser/magican/credential/credential_edge.h"
#include "chrome/browser/magican/credential/credential_request.h"

// This platform's credential store, fetch transport and permission words,
// under neutral names (P7-linux L4, plans/work/out/design-C1impl-p7-linux.md
// §6). macOS: the login keychain, NSURLSession and TCC; credential_mac.h
// keeps the macOS names, which these forward to. Linux: the Secret Service
// (os/linux/secret_service_linux.h), network::SimpleURLLoader on the system
// network context, and the Linux PermissionStatus words (L6).
//
// Everything here may block. Never call it on the UI thread. On Linux the
// store and the transport wait on WaitableEvents, so a ThreadPool caller
// needs base::MayBlock() and base::WithBaseSyncPrimitives().
namespace magican::credential {

// The broker's session source: the engine-session and setup-admin items
// only, with a 64-hex account. A quiet read never prompts.
std::unique_ptr<SessionSource> CreateSessionSource();

// One HTTP request per Send, no cookies, no cache, no redirects followed, a
// capped body. `direct` asks for no proxy; loopback bypasses the proxy on
// Linux anyway.
std::unique_ptr<FetchTransport> CreateFetchTransport();
std::unique_ptr<FetchTransport> CreateFetchTransport(bool direct);
// For a caller that has verified a literal loopback origin.
std::unique_ptr<FetchTransport> CreateDirectLoopbackFetchTransport();
// The contextual-writing service may wait for a model response.
std::unique_ptr<FetchTransport> CreateFetchTransportForAssist();

// Status words "granted", "missing" or "unknown". Never prompts.
std::unique_ptr<TccStatusSource> CreatePermissionStatusSource();

// One named item of the platform store (credential_policy.h's services).
// `allow_ui` false never prompts: a locked or ACL-refused item is
// `kAuthorizationRequired`, and a read while this process's prompt is up is
// `kKeychainBusy`. An error string never contains the item or the account.
base::expected<std::optional<std::string>, std::string> CopyStoredSecret(
    std::string_view service,
    std::string_view account,
    bool allow_ui);
bool StoreSecret(std::string_view service,
                 std::string_view account,
                 std::string_view secret,
                 bool allow_ui);
bool DeleteSecret(std::string_view service,
                  std::string_view account,
                  bool allow_ui,
                  bool missing_ok = false);

// Concrete Edge credential provider over CopyStoredSecret, StoreSecret and
// DeleteSecret (credential_edge_provider.cc). Also declared, for macOS
// callers, in credential_mac.h.
std::unique_ptr<EdgeCredentialProvider> CreateEdgeCredentialProvider();

}  // namespace magican::credential

#endif  // CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_PLATFORM_H_
