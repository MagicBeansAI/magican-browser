// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_pairing_crypto.h"

#include "base/strings/strcat.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "crypto/secure_util.h"

namespace magican::apps_owner {

std::string MacosPairingMac(std::string_view domain,
                            std::string_view material,
                            base::span<const uint8_t, 32> key) {
  credential::Blake3Hasher mac(key);
  const auto message = base::StrCat({R"([")", domain, R"(",)", material, "]"});
  mac.Update(base::as_byte_span(message));
  return mac.FinalHex();
}

bool VerifyMacosPairingMac(std::string_view domain,
                           std::string_view material,
                           base::span<const uint8_t, 32> key,
                           std::string_view signature) {
  const auto expected = MacosPairingMac(domain, material, key);
  return crypto::SecureMemEqual(base::as_byte_span(expected),
                                base::as_byte_span(signature));
}

}  // namespace magican::apps_owner
