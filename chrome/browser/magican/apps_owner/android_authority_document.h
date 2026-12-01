// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_AUTHORITY_DOCUMENT_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_AUTHORITY_DOCUMENT_H_

#include <stdint.h>

#include <optional>
#include <string_view>

#include "chrome/browser/magican/apps_owner/android_owner_status.h"

namespace magican::apps_owner {

struct DesktopIdentityMetadata;

// Validate the exact Desktop-store snapshot before recovery or status. An
// empty store and a nonempty store have distinct high-water points. The
// expected generation comes from the independently authenticated anchor.
std::optional<AndroidOwnerHighWater> VerifyAndroidAuthorityDocument(
    std::string_view body,
    uint64_t expected_generation,
    const DesktopIdentityMetadata& identity,
    int64_t now_ms);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_AUTHORITY_DOCUMENT_H_
