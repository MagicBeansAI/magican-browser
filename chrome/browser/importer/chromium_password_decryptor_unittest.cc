// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_password_decryptor.h"

#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/containers/span.h"
#include "base/strings/string_number_conversions.h"
#include "chrome/common/importer/chromium_import_test_util.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace importer {
namespace {

// Known-answer vectors, computed outside Chromium:
//   key = PBKDF2-HMAC-SHA1("fixture-safe-storage-password", "saltysalt",
//                          1003, 16)
//   ciphertext = AES-128-CBC(key, IV = 16 spaces, PKCS#7, plaintext)
constexpr char kKeychainPassword[] = "fixture-safe-storage-password";
constexpr char kKeyHex[] = "ae1a2f63e3bb06fc8c04a1290801ac5d";
constexpr char kHunter2CiphertextHex[] = "60f50d332a321625a3daff1056a65b4d";
constexpr char kStapleCiphertextHex[] =
    "88c283208a487779e30be567492c52a0ea45dd0b8c0b7376732309df31a31530";

std::vector<uint8_t> FromHex(std::string_view hex) {
  std::vector<uint8_t> bytes;
  CHECK(base::HexStringToBytes(hex, &bytes));
  return bytes;
}

std::vector<uint8_t> V10(std::string_view ciphertext_hex) {
  std::vector<uint8_t> blob = {'v', '1', '0'};
  std::vector<uint8_t> ciphertext = FromHex(ciphertext_hex);
  blob.insert(blob.end(), ciphertext.begin(), ciphertext.end());
  return blob;
}

TEST(ChromiumPasswordDecryptorTest, DerivesKnownKey) {
  SafeStorageKey key =
      DeriveSafeStorageKey(base::as_byte_span(std::string(kKeychainPassword)));
  EXPECT_EQ(FromHex(kKeyHex),
            std::vector<uint8_t>(key.bytes().begin(), key.bytes().end()));
  // The test helper derives independently; both must agree.
  const std::array<uint8_t, 16> helper_key =
      test::DeriveSafeStorageKeyForTesting(kKeychainPassword);
  EXPECT_EQ(base::span(helper_key), key.bytes());
}

TEST(ChromiumPasswordDecryptorTest, DecryptsKnownAnswers) {
  SafeStorageKey key =
      DeriveSafeStorageKey(base::as_byte_span(std::string(kKeychainPassword)));
  EXPECT_EQ("hunter2",
            DecryptChromiumPasswordV10(key, V10(kHunter2CiphertextHex)));
  EXPECT_EQ("correct horse battery staple",
            DecryptChromiumPasswordV10(key, V10(kStapleCiphertextHex)));
}

TEST(ChromiumPasswordDecryptorTest, RoundTripsTestHelperBlobs) {
  const std::array<uint8_t, 16> key_bytes =
      test::DeriveSafeStorageKeyForTesting("another password");
  SafeStorageKey key(key_bytes);
  EXPECT_EQ("p@ss w0rd \xF0\x9F\x94\x91",
            DecryptChromiumPasswordV10(
                key, test::EncryptV10ForTesting(key_bytes,
                                                "p@ss w0rd \xF0\x9F\x94\x91")));
}

TEST(ChromiumPasswordDecryptorTest, RejectsOtherBlobs) {
  SafeStorageKey key =
      DeriveSafeStorageKey(base::as_byte_span(std::string(kKeychainPassword)));
  SafeStorageKey wrong_key =
      DeriveSafeStorageKey(base::as_byte_span(std::string("wrong password")));

  // Wrong key: the padding check fails (verified outside Chromium for this
  // key and ciphertext; in general a wrong key unpads garbage ~1/256 times).
  EXPECT_FALSE(
      DecryptChromiumPasswordV10(wrong_key, V10(kStapleCiphertextHex)));

  // Other versions, plaintext rows, damaged blobs.
  std::vector<uint8_t> v11 = V10(kHunter2CiphertextHex);
  v11[2] = '1';
  EXPECT_FALSE(DecryptChromiumPasswordV10(key, v11));
  const std::string plain = "hunter2";
  EXPECT_FALSE(DecryptChromiumPasswordV10(key, base::as_byte_span(plain)));
  EXPECT_FALSE(
      DecryptChromiumPasswordV10(key, base::as_byte_span(std::string("v10"))));
  std::vector<uint8_t> truncated = V10(kHunter2CiphertextHex);
  truncated.pop_back();
  EXPECT_FALSE(DecryptChromiumPasswordV10(key, truncated));
  EXPECT_FALSE(DecryptChromiumPasswordV10(key, {}));
}

// Computed outside Chromium: PBKDF2("wrong-17") decrypts the "hunter2"
// ciphertext with *valid* PKCS#7 padding (last byte 0x01), leaving 15 bytes
// that are not UTF-8. Only the plaintext check stops this garbage.
constexpr char kPaddingPassingWrongPassword[] = "wrong-17";
constexpr char kPaddingPassingWrongKeyHex[] =
    "5d837204e93bc5fc4b0cd236ae5167bd";

TEST(ChromiumPasswordDecryptorTest, WrongKeyWithValidPaddingIsRejected) {
  SafeStorageKey wrong_key = DeriveSafeStorageKey(
      base::as_byte_span(std::string(kPaddingPassingWrongPassword)));
  ASSERT_EQ(
      FromHex(kPaddingPassingWrongKeyHex),
      std::vector<uint8_t>(wrong_key.bytes().begin(), wrong_key.bytes().end()));
  EXPECT_FALSE(
      DecryptChromiumPasswordV10(wrong_key, V10(kHunter2CiphertextHex)));
}

TEST(ChromiumPasswordDecryptorTest, RejectsImplausiblePlaintext) {
  const std::array<uint8_t, 16> key_bytes =
      test::DeriveSafeStorageKeyForTesting("another password");
  SafeStorageKey key(key_bytes);
  // Control characters, DEL, invalid UTF-8 and empty plaintexts are not
  // passwords Chromium could have saved.
  for (std::string_view plaintext :
       {std::string_view("tab\there"), std::string_view("nul\0x", 5),
        std::string_view("del\x7f"), std::string_view("\xff\xfe"),
        std::string_view("")}) {
    EXPECT_FALSE(DecryptChromiumPasswordV10(
        key, test::EncryptV10ForTesting(key_bytes, plaintext)))
        << plaintext.size();
  }
  // Non-ASCII UTF-8 is fine.
  EXPECT_EQ("p\xC3\xA4ss",
            DecryptChromiumPasswordV10(
                key, test::EncryptV10ForTesting(key_bytes, "p\xC3\xA4ss")));
}

TEST(ChromiumPasswordDecryptorTest, CloneCopiesBytes) {
  SafeStorageKey key =
      DeriveSafeStorageKey(base::as_byte_span(std::string(kKeychainPassword)));
  SafeStorageKey clone = key.Clone();
  EXPECT_EQ(key.bytes(), clone.bytes());
}

TEST(ChromiumPasswordDecryptorTest, MovedFromKeyIsZeroed) {
  SafeStorageKey key =
      DeriveSafeStorageKey(base::as_byte_span(std::string(kKeychainPassword)));
  SafeStorageKey moved(std::move(key));
  EXPECT_EQ(FromHex(kKeyHex),
            std::vector<uint8_t>(moved.bytes().begin(), moved.bytes().end()));
  // NOLINTNEXTLINE(bugprone-use-after-move): checking the cleared state.
  for (uint8_t byte : key.bytes()) {
    EXPECT_EQ(0u, byte);
  }
}

}  // namespace
}  // namespace importer
