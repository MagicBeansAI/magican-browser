// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/paired_sync_join_plan.h"

#include <optional>
#include <string>
#include <vector>

#include "base/json/json_reader.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::welcome {
namespace {

base::DictValue Offer(std::string_view workspace,
                      std::string_view set,
                      std::string_view profile_id,
                      std::string_view generation = "7") {
  auto offer = base::JSONReader::ReadDict(
      R"({"principal":"principal-1","workspace_id":")" +
          std::string(workspace) + R"(","binding":{"sign_in_set":")" +
          std::string(set) + R"(","workspace_generation":")" +
          std::string(generation) + R"("},"profile":{"id":")" +
          std::string(profile_id) + R"(","confirmed":true}})",
      base::JSON_PARSE_RFC);
  return offer ? std::move(*offer) : base::DictValue();
}

TEST(PairedSyncJoinPlanTest, MarksEveryLivePairedWorkspace) {
  auto rows = base::JSONReader::ReadList(
      R"([{"workspaceId":"ws_a","paired":false},)"
      R"({"workspaceId":"ws_b","paired":false},)"
      R"({"workspaceId":"ws_c","paired":true}])",
      base::JSON_PARSE_RFC);
  ASSERT_TRUE(rows);
  const auto marked =
      MarkJoinWorkspacesPaired(*rows, {"ws_a", "ws_c"});
  ASSERT_EQ(marked.size(), 3u);
  EXPECT_TRUE(marked[0].GetDict().FindBool("paired").value_or(false));
  EXPECT_FALSE(marked[1].GetDict().FindBool("paired").value_or(true));
  EXPECT_TRUE(marked[2].GetDict().FindBool("paired").value_or(false));
}

TEST(PairedSyncJoinPlanTest, DeduplicatesSharedSignInSetAndRefusesConflict) {
  auto deduplicated = DeduplicatePairedOffersBySignInSet(
      {Offer("ws_a", "work", "sp_11111111111111111111111111111111"),
       Offer("ws_a_alias", "work", "sp_11111111111111111111111111111111"),
       Offer("ws_b", "personal", "sp_22222222222222222222222222222222")});
  ASSERT_TRUE(deduplicated);
  ASSERT_EQ(deduplicated->size(), 2u);
  EXPECT_EQ(*(*deduplicated)[0].FindString("workspace_id"), "ws_a");
  EXPECT_EQ(*(*deduplicated)[1].FindString("workspace_id"), "ws_b");

  EXPECT_FALSE(DeduplicatePairedOffersBySignInSet(
      {Offer("ws_a", "work", "sp_11111111111111111111111111111111"),
       Offer("ws_a_alias", "work", "sp_33333333333333333333333333333333")}));
  EXPECT_FALSE(DeduplicatePairedOffersBySignInSet(
      {Offer("ws_a", "work", "sp_11111111111111111111111111111111", "7"),
       Offer("ws_a_alias", "work", "sp_11111111111111111111111111111111",
             "8")}));
  EXPECT_FALSE(DeduplicatePairedOffersBySignInSet({}));
}

}  // namespace
}  // namespace magican::welcome
