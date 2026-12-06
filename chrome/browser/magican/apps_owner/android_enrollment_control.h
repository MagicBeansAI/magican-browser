// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_ENROLLMENT_CONTROL_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_ENROLLMENT_CONTROL_H_

#include <optional>
#include <string>
#include <string_view>

namespace magican::apps_owner {

enum class AndroidEnrollmentControl {
  kBegin,
  kCancel,
  kListTargets,
};

struct SignedAndroidEnrollmentRequest {
  std::string_view route;
  std::string body;
};

// Only the trusted This Mac handler may enter here. The browser loads its
// selected owner identity and signs a closed operation with a fresh nonce.
// The signed envelope remains in the browser process.
std::optional<SignedAndroidEnrollmentRequest> PrepareAndroidEnrollmentRequest(
    AndroidEnrollmentControl action,
    std::string_view trust_mode,
    std::string_view connection_mode,
    std::string_view enrollment_id);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_ENROLLMENT_CONTROL_H_
