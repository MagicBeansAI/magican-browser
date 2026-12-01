// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_CRYPTO_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_CRYPTO_H_

#include <stdint.h>

#include <string>
#include <string_view>

#include "base/containers/span.h"

namespace magican::apps_owner {

// The legacy contract signs a JSON tuple of the domain and an already
// canonical material object using keyed BLAKE3.
std::string MacosPairingMac(std::string_view domain,
                            std::string_view material,
                            base::span<const uint8_t, 32> key);

bool VerifyMacosPairingMac(std::string_view domain,
                           std::string_view material,
                           base::span<const uint8_t, 32> key,
                           std::string_view signature);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PAIRING_CRYPTO_H_
