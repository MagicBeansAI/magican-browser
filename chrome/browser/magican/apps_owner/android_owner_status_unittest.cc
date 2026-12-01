// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_owner_status.h"

#include <stdint.h>

#include <string>

#include "base/strings/strcat.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

TEST(AndroidOwnerStatusTest, PreservesFullWidthContractSigningMaterial) {
  const std::string identity = "blake3:" + std::string(64, 'a');
  const std::string prior = "blake3:" + std::string(64, 'b');
  const std::string request = base::StrCat(
      {R"({"desktop_identity_digest":")", identity,
       R"(","known_latest_receipt_digest":")", prior,
       R"(","challenge_nonce":"runtime:fixture/status#7",)",
       R"("known_owner_generation":18446744073709551615,)",
       R"("schema":"magician.android-apps-owner.v1",)",
       R"("issued_at_ms":1720000000000,"expires_at_ms":1720000030000})"});
  const auto challenge = ParseAndroidOwnerStatusChallenge(request);
  ASSERT_TRUE(challenge.has_value());
  ASSERT_EQ(UINT64_MAX, challenge->known_owner_generation);
  const AndroidOwnerHighWater high_water{UINT64_MAX,
                                         "blake3:" + std::string(64, 'c')};
  const auto bytes = internal::AndroidOwnerStatusSigningBytes(
      *challenge, high_water, identity, "desktop-identity:fixture",
      1720000000123);
  ASSERT_TRUE(bytes.has_value());
  EXPECT_EQ("51964de99467788004836094a2942e0ad1bdda5a02b2c1f8591d320e4231d58a",
            credential::Blake3DocumentHex(*bytes));
  EXPECT_FALSE(internal::AndroidOwnerStatusSigningBytes(
      *challenge, high_water, identity, "desktop-identity:fixture",
      1720000030000));

  std::string duplicate = request.substr(0, request.size() - 1);
  duplicate += R"(,"known_owner_generation":1})";
  EXPECT_FALSE(ParseAndroidOwnerStatusChallenge(duplicate));
}

}  // namespace
}  // namespace magican::apps_owner
