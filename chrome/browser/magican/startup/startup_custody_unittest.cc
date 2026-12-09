// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/startup_custody.h"

#include <array>
#include <string>
#include <utility>

#include "base/files/scoped_temp_dir.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/values.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"
#include "chrome/browser/magican/startup/startup_packaged_exchange.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::startup {
namespace {

TEST(StartupCustodyTest, SeparatesProfilesAndCanonicalEngineEndpoints) {
  const auto first = MakeCustodyOwner(base::FilePath("/test/profile-a"));
  const auto second = MakeCustodyOwner(base::FilePath("/test/profile-b"));
  const auto a = CustodyAccount(first, GURL("http://127.0.0.1:3002"));
  EXPECT_EQ(a.size(), 64u);
  EXPECT_TRUE(a == CustodyAccount(first, GURL("http://127.0.0.1:3002/")));
  EXPECT_TRUE(a != CustodyAccount(second, GURL("http://127.0.0.1:3002")));
  EXPECT_TRUE(a != CustodyAccount(first, GURL("http://127.0.0.1:3003")));
  EXPECT_TRUE(CustodyAccount(first, GURL("https://example.com/")).empty());
  EXPECT_TRUE(
      CustodyAccount(first, GURL("http://127.0.0.1:3002/login")).empty());
  EXPECT_TRUE(
      CustodyAccount(first, GURL("http://user@127.0.0.1:3002")).empty());
}

TEST(StartupCustodyTest, ValidatesBrokeredSessionEnvelope) {
  auto body = base::DictValue()
                  .Set("token", base::StrCat({"mag_", std::string(43, 'A')}))
                  .Set("token_type", "Bearer")
                  .Set("principal", "fixture")
                  .Set("workspace", "default")
                  .Set("expires_at", "2099-01-01T00:00:00Z");
  Scope scope;
  const GURL engine("http://127.0.0.1:3002");
  auto parse = [&] {
    return ParseCustodyLogin(engine, *base::WriteJson(body), &scope);
  };
  EXPECT_TRUE(parse().has_value());
  body.Set("expires_at", "2000-01-01T00:00:00Z");
  EXPECT_FALSE(parse().has_value());
  body.Set("expires_at", "2099-01-01T00:00:00Z");
  body.Set("token", base::StrCat({"mgt_", std::string(43, 'A')}));
  EXPECT_FALSE(parse().has_value());
}

TEST(StartupCustodyTest, InvalidatesDelayedWorkOnRetirementOrDocumentEnd) {
  auto revision = base::MakeRefCounted<CustodyRevision>(std::in_place, 1u);
  auto document = base::MakeRefCounted<CustodyLiveness>(std::in_place, true);
  CustodyTicket first{revision, 1u, document};
  EXPECT_TRUE(first.current());
  revision->data.store(2u);
  EXPECT_FALSE(first.current());
  CustodyTicket next{revision, 2u, document};
  EXPECT_TRUE(next.current());
  document->data.store(false);
  EXPECT_FALSE(next.current());
}

TEST(StartupCustodyTest, InactiveHeadAndForeignOriginRefuseBeforeKeychain) {
  base::ScopedTempDir profile;
  ASSERT_TRUE(profile.CreateUniqueTempDir());
  const auto owner = MakeCustodyOwner(profile.GetPath());
  auto parent = apps_owner::StateDirectory::OpenAppData(profile.GetPath());
  ASSERT_TRUE(parent.has_value());
  auto dir = parent->OpenPrivateChild("feed-first-session", true);
  ASSERT_TRUE(dir.has_value());
  const GURL engine("http://127.0.0.1:3002");
  auto result = ReadCustody(owner, engine);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error(), CustodyResult::kMissing);

  auto head =
      base::DictValue()
          .Set("origin", "http://127.0.0.1:3002")
          .Set("record", base::Uuid::GenerateRandomV4().AsLowercaseString())
          .Set("active", false);
  auto write = [&] {
    return dir->Replace("activation.json", *base::WriteJson(head), 1024)
        .has_value();
  };
  ASSERT_TRUE(write());
  auto inactive = ReadCustody(owner, engine);
  ASSERT_FALSE(inactive.has_value());
  EXPECT_EQ(inactive.error(), CustodyResult::kRetired);

  head.Set("active", true);
  ASSERT_TRUE(write());
  auto mismatch = ReadCustody(owner, GURL("http://127.0.0.1:3003"));
  ASSERT_FALSE(mismatch.has_value());
  EXPECT_EQ(mismatch.error(), CustodyResult::kRetired);
}

TEST(StartupCustodyTest, ConditionalRetirementLeavesSupersededHeadUntouched) {
  base::ScopedTempDir profile;
  ASSERT_TRUE(profile.CreateUniqueTempDir());
  const auto owner = MakeCustodyOwner(profile.GetPath());
  auto parent = apps_owner::StateDirectory::OpenAppData(profile.GetPath());
  ASSERT_TRUE(parent.has_value());
  auto dir = parent->OpenPrivateChild("feed-first-session", true);
  ASSERT_TRUE(dir.has_value());
  auto revision = base::MakeRefCounted<CustodyRevision>(std::in_place, 1u);
  const CustodyTicket ticket{revision, 1u, nullptr};
  const BearerTag expected{};
  EXPECT_EQ(RetireCustody(owner, ticket, expected).result,
            CustodyResult::kRetired);

  const auto head = base::WriteJson(
      base::DictValue()
          .Set("origin", "http://127.0.0.1:3002")
          .Set("record", base::Uuid::GenerateRandomV4().AsLowercaseString())
          .Set("active", true));
  ASSERT_TRUE(head.has_value());
  ASSERT_TRUE(dir->Replace("activation.json", *head, 1024).has_value());
  revision->data.store(2u);
  EXPECT_EQ(RetireCustody(owner, ticket, expected).result,
            CustodyResult::kStale);
  const auto persisted = dir->Read("activation.json", 1024);
  ASSERT_TRUE(persisted.has_value());
  EXPECT_TRUE(*persisted == head);
}

TEST(StartupCustodyTest, ProfileAcquisitionHasFiveBackoffs) {
  constexpr std::array delays{1, 2, 4, 8, 16};
  for (size_t i = 0; i < delays.size(); ++i) {
    EXPECT_EQ(PackagedRetryDelay(i), base::Seconds(delays[i]));
  }
  EXPECT_FALSE(PackagedRetryDelay(delays.size()));
}

}  // namespace
}  // namespace magican::startup
