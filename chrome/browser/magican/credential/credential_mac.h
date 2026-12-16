// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_MAC_H_
#define CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_MAC_H_

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/credential/credential_edge.h"
#include "chrome/browser/magican/credential/credential_request.h"

namespace magican::credential {

// A process-local generation for writes to the browser's engine session.
// Zero while a rotation is in progress. Reading it never touches Keychain.
// Owner ruling: legacy Tauri writers are retired and cross-process Tauri
// session changes are outside the supported custody configuration. This
// generation and its commit fence do not observe writes by other processes.
uint64_t EngineSessionGeneration();
// Blocking-worker commit fence; fails closed if an engine-session mutation
// is in progress or has changed the captured generation.
bool RunIfEngineSessionCurrent(uint64_t generation,
                               base::OnceCallback<bool()> commit);

// TCCAccessPreflight codes: 0 granted, 1 denied, anything else unknown.
// The mapper does not open a file. Tests call this instead of FullDiskWord.
std::string FullDiskWordForPreflight(int code);
// Check this process's Full Disk Access grant without a file probe or prompt.
std::string ReadMacFullDiskAccess();

std::unique_ptr<SessionSource> CreateLoginKeychain();
std::unique_ptr<FetchTransport> CreateUrlSessionTransport();
// A direct session for a caller that has verified a literal loopback origin.
std::unique_ptr<FetchTransport> CreateDirectLoopbackUrlSessionTransport();
std::unique_ptr<FetchTransport> CreateDirectLoopbackUrlSessionTransport(
    base::TimeDelta budget);
std::unique_ptr<FetchTransport> CreateUrlSessionTransport(bool direct);
// The contextual-writing service may wait for a model response. Keep the
// ordinary credential broker budget unchanged.
std::unique_ptr<FetchTransport> CreateUrlSessionTransportForAssist();
// Assist SSE transport. Chunks are delivered on the URLSession delegate
// sequence; returning false cancels the request.
std::unique_ptr<StreamingFetchTransport>
CreateUrlSessionStreamingTransportForAssist();
// Catalog reads fail closed at Desktop's 1500 ms. The model wait stays on
// CreateUrlSessionTransportForAssist.
std::unique_ptr<FetchTransport> CreateUrlSessionTransportForBudget(
    base::TimeDelta budget);
std::unique_ptr<TccStatusSource> CreateMacTccStatus();

// Native browser sync only. The credential broker uses its own service policy.
inline constexpr char kSyncKeyKeychainService[] =
    "ai.magicbeans.magican.sync-key";

// Login-keychain generic password. `allow_ui` false must not prompt.
// The query carries kSecUseAuthenticationUI and an LAContext. This
// function does not toggle SecKeychainSetUserInteractionAllowed and
// does not take crypto::apple::GetSecurityFrameworkLock, so a Settings
// prompt does not stall a TLS client-certificate lookup. A quiet call
// while a prompt is already up returns `kKeychainBusy` and does not
// copy. An ACL refusal is `authorization_required`. The socket broker
// does not call these directly. The Edge provider does.
base::expected<std::optional<std::string>, std::string> CopyGenericPassword(
    std::string_view service,
    std::string_view account,
    bool allow_ui);
// With `replace_existing` false, an existing item is left untouched.
bool StoreGenericPassword(std::string_view service,
                          std::string_view account,
                          std::string_view secret,
                          bool allow_ui,
                          bool replace_existing = true);
bool DeleteGenericPassword(std::string_view service,
                           std::string_view account,
                           bool allow_ui,
                           bool missing_ok = false);

// Concrete Edge credential provider. X1 calls this when it registers
// EdgeBrowserPlatform. This process does not register one at startup.
std::unique_ptr<EdgeCredentialProvider> CreateEdgeCredentialProvider();

}  // namespace magican::credential

#endif  // CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_MAC_H_
