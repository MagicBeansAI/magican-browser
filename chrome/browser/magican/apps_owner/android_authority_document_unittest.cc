// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_authority_document.h"

#include <limits>
#include <string>

#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "chrome/browser/magican/apps_owner/desktop_identity.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

constexpr std::string_view kReceipt =
    R"json({)json"
    R"json("schema":"magician.android-apps-owner.v1",)json"
    R"json("proposal_digest":"blake3:60cc0a13e925233db260b85ad9f6b029124af0ef57fa149eb12d4bb92d903b8e",)json"
    R"json("proposal_id":"proposal:fixture",)json"
    R"json("owner_generation":18446744073709551615,)json"
    R"json("previous_receipt_digest":"blake3:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",)json"
    R"json("desktop_identity_digest":"blake3:e7c1858fbf4c5d673479499b88964c9138021538d0a3ec842b8f1b2c0ff92156",)json"
    R"json("principal":"principal",)json"
    R"json("workspace":"work",)json"
    R"json("operation":"approve_actions",)json"
    R"json("enrollment_id":"enrollment:fixture",)json"
    R"json("target_ref":"android-device:fixture",)json"
    R"json("device_label":"Écran \"<fixture>\" \\ notes",)json"
    R"json("key_id":"android:fixture",)json"
    R"json("automation_identity_digest":"blake3:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",)json"
    R"json("owner_app_package":"ai.magicbeans.magican",)json"
    R"json("app_version_code":1,)json"
    R"json("app_signing_sha256":"cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc",)json"
    R"json("apk_sha256":"dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd",)json"
    R"json("attestation_root_sha256":"eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee",)json"
    R"json("attestation_security_level":"tee",)json"
    R"json("attestation_policy_digest":"blake3:ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",)json"
    R"json("expected_review_generation":7,)json"
    R"json("resulting_review_generation":8,)json"
    R"json("actions":["snapshot","screenshot","launch","close","tap","type","key","scroll"],)json"
    R"json("allowed_packages":["com.example.reader"],)json"
    R"json("display_digest":"blake3:81acbb0e45016ef91c6f0ab39a349e2122d483f70595bdade76646b8b359dd33",)json"
    R"json("issued_at_ms":1000,)json"
    R"json("expires_at_ms":2000,)json"
    R"json("signed_at_ms":1200,)json"
    R"json("desktop_identity_key_id":"desktop-identity:fixture",)json"
    R"json("desktop_identity_signature_hex":"8496cfd64a6d3615d8dd1b9aab2b9ee822a31b57a15c02fe7821771ebf4620f7123109d18582ce3a206cdb5581ed330c1a92cd8bb730cd074c773d0b8771370f"})json";

TEST(AndroidAuthorityDocumentTest, VerifiesSignedSavedHeadAtFullGeneration) {
  const DesktopIdentityMetadata identity{
      "desktop-identity:fixture",
      "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
      "blake3:"
      "e7c1858fbf4c5d673479499b88964c9138021538d0a3ec842b8f1b2c0ff92156"};
  constexpr std::string_view kReceiptDigest =
      "blake3:34914b70bce9162be8e12b65df02bf765b3c2ac6557b68bc803d27e33c8c3970";
  constexpr auto kGeneration = std::numeric_limits<uint64_t>::max();
  const auto header = base::StrCat(
      {R"({"schema":"magician.desktop.android-owner-store.v1",)",
       R"("desktop_identity_digest":")", identity.fingerprint,
       R"(","owner_generation":18446744073709551615,"latest_receipt_digest":")",
       kReceiptDigest, R"(","latest_receipt":)", kReceipt, R"(,"records":[)"});
  const auto body = base::StrCat({header, kReceipt, "]}"});
  const auto result =
      VerifyAndroidAuthorityDocument(body, kGeneration, identity, 30000);
  ASSERT_TRUE(result);
  EXPECT_EQ(result->generation, kGeneration);
  ASSERT_TRUE(result->latest_receipt_digest);
  EXPECT_EQ(*result->latest_receipt_digest, kReceiptDigest);

  EXPECT_FALSE(
      VerifyAndroidAuthorityDocument(body, kGeneration - 1, identity, 30000));
  EXPECT_FALSE(VerifyAndroidAuthorityDocument(base::StrCat({header, "]}"}),
                                              kGeneration, identity, 30000));
  EXPECT_FALSE(VerifyAndroidAuthorityDocument(
      base::StrCat({header, kReceipt, ",", kReceipt, "]}"}), kGeneration,
      identity, 30000));
  auto changed = body;
  base::ReplaceFirstSubstringAfterOffset(&changed, 0, "android:fixture",
                                         "android:changed");
  EXPECT_FALSE(
      VerifyAndroidAuthorityDocument(changed, kGeneration, identity, 30000));
}

}  // namespace
}  // namespace magican::apps_owner
