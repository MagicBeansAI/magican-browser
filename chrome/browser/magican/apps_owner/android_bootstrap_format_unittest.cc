// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_bootstrap_format.h"

#include <string>

#include "chrome/browser/magican/apps_owner/android_owner_status.h"
#include "chrome/browser/magican/apps_owner/desktop_identity.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

std::string Digest(char hex) {
  return "blake3:" + std::string(64, hex);
}

TEST(AndroidBootstrapRebindTest, FinalizedReplayKeepsHistoricalHead) {
  const DesktopIdentityMetadata identity{"desktop:one", std::string(64, 'a'),
                                         Digest('a')};
  const AndroidBootstrapNonce bound{"original-nonce", 100, 200};
  const AndroidOwnerHighWater original{7, Digest('b')};
  const AndroidOwnerHighWater advanced{8, Digest('c')};
  const auto retained =
      MakeAndroidBootstrapRebind(bound, identity, Digest('d'), original);
  auto replay = VerifyAndroidBootstrapRebind(retained.json, bound, identity,
                                              advanced, true);
  ASSERT_TRUE(replay);
  EXPECT_EQ(retained.digest, replay->digest);
  EXPECT_EQ(retained.display_digest, replay->display_digest);
  EXPECT_EQ(original.generation, replay->generation);
  EXPECT_EQ(original.latest_receipt_digest, replay->latest_receipt_digest);
  EXPECT_FALSE(VerifyAndroidBootstrapRebind(retained.json, bound, identity,
                                            advanced));
  EXPECT_FALSE(VerifyAndroidBootstrapRebind(
      retained.json, bound, identity, AndroidOwnerHighWater{6, Digest('e')},
      true));
  EXPECT_FALSE(VerifyAndroidBootstrapRebind(
      retained.json, bound, identity, AndroidOwnerHighWater{7, Digest('e')},
      true));
  const AndroidBootstrapNonce different{"different-nonce", 100, 200};
  EXPECT_FALSE(VerifyAndroidBootstrapRebind(retained.json, different, identity,
                                           advanced, true));
}

TEST(AndroidBootstrapRebindTest, ExpiryAbandonsOnlyUnspentCorrelation) {
  const DesktopIdentityMetadata identity{"desktop:one", std::string(64, 'a'),
                                         Digest('a')};
  const AndroidBootstrapNonce old{"old-nonce", 100, 200};
  const AndroidOwnerHighWater original{7, Digest('b')};
  const AndroidOwnerHighWater advanced{8, Digest('c')};
  const auto retained =
      MakeAndroidBootstrapRebind(old, identity, Digest('d'), original);
  EXPECT_FALSE(VerifyAndroidBootstrapRebind(retained.json, old, identity,
                                            advanced));
  EXPECT_FALSE(CanExpireUnspentAndroidBootstrap(old, false, 199));
  EXPECT_FALSE(CanExpireUnspentAndroidBootstrap(old, true, 200));
  EXPECT_TRUE(CanExpireUnspentAndroidBootstrap(old, false, 200));

  const AndroidBootstrapNonce next{"new-nonce", 200, 300};
  const auto offer =
      MakeAndroidBootstrapRebind(next, identity, Digest('d'), advanced);
  EXPECT_TRUE(VerifyAndroidBootstrapRebind(offer.json, next, identity, advanced));
  EXPECT_FALSE(CanExpireUnspentAndroidBootstrap(next, false, 200));
}

}  // namespace
}  // namespace magican::apps_owner
