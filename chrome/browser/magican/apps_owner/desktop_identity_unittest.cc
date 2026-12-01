// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/desktop_identity.h"

#include <string>

#include "base/strings/string_number_conversions.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

// RFC 8032 test vector encoded with Ring's PKCS#8 v2 envelope.
constexpr std::string_view kFixture =
    "MFECAQEwBQYDK2VwBCIEIJ1hsZ3v/VpguoRK9JLsLMREScVpezJpGXA7rAMcrn9ggSEA"
    "11qYAYKxCrfVS/7TyWQHOg7hcvPapiMlrwIaaPcHURo=";

TEST(DesktopIdentityTest, ImportsRingKeyAndChecksEmbeddedPublicKey) {
  auto key = DecodeLegacyDesktopIdentity(kFixture);
  ASSERT_TRUE(key);
  const auto public_key = key->ToEd25519PublicKey();
  EXPECT_EQ("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
            base::HexEncodeLower(public_key));

  std::string wrong_public(kFixture);
  wrong_public[70] = 'X';
  EXPECT_FALSE(DecodeLegacyDesktopIdentity(wrong_public));
  EXPECT_FALSE(DecodeLegacyDesktopIdentity(kFixture.substr(1)));
}

}  // namespace
}  // namespace magican::apps_owner
