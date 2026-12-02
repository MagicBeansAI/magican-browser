// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_OS_CAPABILITY_H_
#define CHROME_BROWSER_MAGICAN_OS_OS_CAPABILITY_H_

#include <string_view>

#include "base/types/expected.h"

namespace magican::os {

// Availability describes the implementation. A supported capability can
// still have a denied, unknown, or temporarily unavailable grant.
enum class OsAvailability { kSupported, kUnsupported };

enum class OsError {
  kUnsupported,
  kUnavailable,
  kInvalidArgument,
  kPermissionDenied,
  kAuthorizationRequired,
  kBusy,
  kFailed,
};

struct OsFailure {
  OsError code;
  // Adapters may attach fixed caller-safe text. Never include caller data,
  // credentials, or raw OS errors that may contain either.
  std::string_view detail;
};

template <typename T>
using OsResult = base::expected<T, OsFailure>;

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_OS_CAPABILITY_H_
