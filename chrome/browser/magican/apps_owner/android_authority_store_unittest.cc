// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_authority_store.h"

#include <limits>
#include <string>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

TEST(AndroidAuthorityStoreTest, AnchorPreservesLegacyFullWidthGeneration) {
  const std::string identity = "blake3:" + std::string(64, 'a');
  const std::string digest = "blake3:" + std::string(64, 'b');
  const AndroidAnchor anchor{
      .desktop_identity_digest = identity,
      .committed =
          AndroidAnchorPoint{std::numeric_limits<uint64_t>::max(), digest},
      .pending = std::nullopt,
  };
  const std::string encoded = EncodeAndroidAnchor(anchor);
  // Same serialized anchor as the Desktop golden.
  EXPECT_EQ(
      "{\"schema\":\"magician.desktop.android-owner-anchor.v1\","
      "\"desktop_identity_digest\":\"" +
          identity +
          "\",\"committed\":{\"generation\":18446744073709551615,"
          "\"document_digest\":\"" +
          digest + "\"},\"pending\":null}",
      encoded);
  EXPECT_EQ(anchor, DecodeAndroidAnchor(encoded));

  auto wrapped = anchor;
  wrapped.pending = AndroidAnchorPoint{1, digest};
  EXPECT_FALSE(DecodeAndroidAnchor(EncodeAndroidAnchor(wrapped)));
}

TEST(AndroidAuthorityStoreTest, AnchorRequiresTheExactPendingSuccessor) {
  const std::string identity = "blake3:" + std::string(64, 'a');
  const std::string digest = "blake3:" + std::string(64, 'b');
  AndroidAnchor anchor{
      .desktop_identity_digest = identity,
      .committed = std::nullopt,
      .pending = AndroidAnchorPoint{1, digest},
  };
  EXPECT_EQ(anchor, DecodeAndroidAnchor(EncodeAndroidAnchor(anchor)));
  anchor.committed = AndroidAnchorPoint{1, digest};
  anchor.pending->generation = 3;
  EXPECT_FALSE(DecodeAndroidAnchor(EncodeAndroidAnchor(anchor)));
}

TEST(AndroidAuthorityStoreTest, MatchesDesktopDocumentAndAccountDigests) {
  EXPECT_EQ(
      "blake3:7a25c61e5eaf660ff308d5eea3e8c6eac79314c092234a8b6c132e3a0ae03814",
      AndroidAuthorityDocumentDigest(R"({"generation":18446744073709551615})"));
  EXPECT_EQ(
      "authority-"
      "542d811248e7e77bbc57a96b98446a2c24ac0ccf31c7125f8a372607bf979425",
      AndroidOwnerAnchorAccount(base::FilePath(
          "/Users/fixture/Library/Application Support/"
          "ai.magicbeans.magican.desktop/app-android-owner-v1")));
}

TEST(AndroidAuthorityStoreTest, CreatesThePrivateDirectoryForAFreshOwner) {
  base::ScopedTempDir temporary;
  ASSERT_TRUE(temporary.CreateUniqueTempDirUnderPath(base::FilePath("/tmp")));
  const auto data = StateDirectory::OpenAppData(temporary.GetPath());
  ASSERT_TRUE(data.has_value());
  const auto coordination = data->OpenPrivateChild(kOwnerDirectory, true);
  ASSERT_TRUE(coordination.has_value());
  ASSERT_TRUE(coordination->Replace(kOwnerMarker, "browser\n", 16).has_value());
  const auto owner = OwnerStore::OpenForBrowser(temporary.GetPath());
  ASSERT_TRUE(owner.has_value());
  ASSERT_TRUE(
      AndroidAuthorityStore::Open(*owner, "blake3:" + std::string(64, 'a'))
          .has_value());
  const auto directory = data->OpenPrivateChild("app-android-owner-v1");
  ASSERT_TRUE(directory.has_value());
  const auto canonical = directory->CanonicalPath();
  ASSERT_TRUE(canonical.has_value());
  EXPECT_EQ(base::MakeAbsoluteFilePath(
                temporary.GetPath().AppendASCII("app-android-owner-v1")),
            *canonical);
  const auto state = directory->Read("authority.json", 4096);
  ASSERT_TRUE(state.has_value());
  EXPECT_FALSE(state->has_value());
}

}  // namespace
}  // namespace magican::apps_owner
