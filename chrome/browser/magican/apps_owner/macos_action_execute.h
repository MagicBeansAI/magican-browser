// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_ACTION_EXECUTE_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_ACTION_EXECUTE_H_

#include <stddef.h>
#include <stdint.h>

#include <optional>
#include <string>

#include "base/values.h"
#include "chrome/browser/magican/credential/credential_request.h"

namespace magican::apps_owner {

class MacosPrivateIo;
struct MacosActionAuthority;
struct MacosActionRequest;

// Quiet live observation of the selected private CUA process. Missing
// Accessibility yields an empty result.
std::optional<std::string> ObserveMacosCuaTccPolicy(MacosPrivateIo& io);

// Enter only after verifying the permit, consuming its durable nonce and
// obtaining the private owner connection under the physical lease.
credential::AppsOwnerReply ExecuteMacosAction(
    MacosPrivateIo& io,
    const MacosActionAuthority& authority,
    MacosActionRequest action);

namespace internal {

std::optional<std::string> EncodeMacosActionReceipt(
    const base::DictValue& receipt,
    uint64_t tcc_epoch,
    size_t result_limit);

}  // namespace internal

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_ACTION_EXECUTE_H_
