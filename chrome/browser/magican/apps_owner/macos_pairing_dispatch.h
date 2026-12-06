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
struct DesktopIdentityApproval;

// Serialise these calls and action admission against trusted Settings
// transitions. The owner and all Keychain work belong on blocking workers.
std::optional<MacosActionAuthority> ReadMacosActionAuthority(
    const OwnerStore& owner);

credential::AppsOwnerReply DispatchMacosPairing(
    const OwnerStore& owner,
    credential::AppsOwnerOperation operation,
    std::string_view body,
    const DesktopIdentityApproval* identity_approval,
    int64_t now_ms);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_DISPATCH_H_
