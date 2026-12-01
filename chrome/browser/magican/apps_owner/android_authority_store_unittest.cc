// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_authority_store.h"

#include <limits>
#include <string>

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
  EXPECT_NE(std::string::npos,
            encoded.find("\"generation\":18446744073709551615"));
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

}  // namespace
}  // namespace magican::apps_owner
