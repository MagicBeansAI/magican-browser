// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_MAC_H_
#define CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_MAC_H_

#include <memory>
#include <string>
#include <string_view>

#include "base/types/expected.h"
#include "chrome/browser/magican/credential/credential_edge.h"
#include "chrome/browser/magican/credential/credential_request.h"

namespace magican::credential {

// TCCAccessPreflight codes: 0 granted, 1 denied, anything else unknown.
// The mapper does not open a file. Tests call this instead of FullDiskWord.
std::string FullDiskWordForPreflight(int code);
// Check this process's Full Disk Access grant without a file probe or prompt.
std::string ReadMacFullDiskAccess();

std::unique_ptr<SessionSource> CreateLoginKeychain();
std::unique_ptr<FetchTransport> CreateUrlSessionTransport();
std::unique_ptr<TccStatusSource> CreateMacTccStatus();

// Login-keychain generic password. `allow_ui` false must not prompt.
// File-based items ignore LAContext and kSecUseAuthenticationUI, so a
// quiet call sets SecKeychainSetUserInteractionAllowed(false) while it
// holds crypto::apple::GetSecurityFrameworkLock, the same lock Chromium's
// other legacy flag writer holds for the whole guarded call. A quiet
// call that would wait on that lock, or on a prompt, returns
// `authorization_required` and does not copy. The socket broker does
// not call these directly. The Edge provider does.
base::expected<std::optional<std::string>, std::string> CopyGenericPassword(
    std::string_view service,
    std::string_view account,
    bool allow_ui);
bool StoreGenericPassword(std::string_view service,
                          std::string_view account,
                          std::string_view secret,
                          bool allow_ui);
bool DeleteGenericPassword(std::string_view service,
                           std::string_view account,
                           bool allow_ui);

// Concrete Edge credential provider. X1 calls this when it registers
// EdgeBrowserPlatform. This process does not register one at startup.
std::unique_ptr<EdgeCredentialProvider> CreateEdgeCredentialProvider();

}  // namespace magican::credential

#endif  // CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_MAC_H_
