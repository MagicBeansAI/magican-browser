// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/purposes/cluster_loose_tabs.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::purposes {
namespace {

TEST(MagicanLooseTabClustersTest, ReadsDisjointSubsetsAndEmptyResult) {
  const auto clusters = ParseLooseTabClusters(R"({"groups":[[0,2],[1,4]]})", 5);
  ASSERT_TRUE(clusters);
  EXPECT_EQ(*clusters, (LooseTabClusters{{0, 2}, {1, 4}}));

  const auto empty = ParseLooseTabClusters(R"({"groups":[]})", 3);
  ASSERT_TRUE(empty);
  EXPECT_TRUE(empty->empty());
}

TEST(MagicanLooseTabClustersTest, RejectsInvalidOrRepeatedIndices) {
  for (const auto response : {
           R"({"groups":[[0,2],[2,4]]})",
           R"({"groups":[[0,0]]})",
           R"({"groups":[[-1,2]]})",
           R"({"groups":[[0,5]]})",
           R"({"groups":[[0,"1"]]})",
           R"({"groups":[[0]]})",
           R"({"groups":[4]})",
       }) {
    EXPECT_FALSE(ParseLooseTabClusters(response, 5)) << response;
  }
}

}  // namespace
}  // namespace magican::purposes
