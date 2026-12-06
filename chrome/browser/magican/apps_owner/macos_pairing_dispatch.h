// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_DISPATCH_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_DISPATCH_H_

#include <stdint.h>

#include <optional>
#include <string_view>

#include "chrome/browser/magican/apps_owner/macos_action_request.h"
#include "chrome/browser/magican/credential/credential_request.h"

namespace magican::apps_owner {

class OwnerStore;

// Serialise these calls and action admission against trusted Settings
// transitions. The owner and all Keychain work belong on blocking workers.
std::optional<MacosActionAuthority> ReadMacosActionAuthority(
    const OwnerStore& owner);

credential::AppsOwnerReply DispatchMacosPairing(
    const OwnerStore& owner,
    credential::AppsOwnerOperation operation,
    std::string_view body,
    int64_t now_ms);

// These methods are for the trusted, local This Mac Settings document.
// Begin requires a consumed activation before this worker is called.
base::DictValue ReadMacosPairingSettings();
base::DictValue BeginMacosPairingIdentityApproval();
base::DictValue ApproveMacosPairingSettings(const base::DictValue& args);
base::DictValue RevokeMacosPairingSettings();
base::DictValue ResetMacosPairingSettings(const base::DictValue& args);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_DISPATCH_H_
