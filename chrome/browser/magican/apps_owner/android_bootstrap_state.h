// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_BOOTSTRAP_STATE_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_BOOTSTRAP_STATE_H_

#include <cstdint>

#include "base/values.h"

namespace magican::apps_owner {

class OwnerStore;
struct AndroidOwnerHighWater;
struct DesktopIdentityMetadata;

// Serve one connection after the listener has validated its path identity.
// Runtime identity is checked before the readiness barrier or any read.
void ServeAndroidBootstrap(int socket);

// Commands for the top-level This Mac WebUI.
base::DictValue ReadAndroidBootstrapOffer();

// Call while holding the Apps owner lease before signing an authority change.
bool HasPendingAndroidBootstrap(const OwnerStore& owner,
                                const DesktopIdentityMetadata& identity,
                                const AndroidOwnerHighWater& high_water,
                                int64_t now);
base::DictValue BeginAndroidBootstrapApproval(const base::DictValue& args);
base::DictValue ConfirmAndroidBootstrapApproval(const base::DictValue& args);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_BOOTSTRAP_STATE_H_
