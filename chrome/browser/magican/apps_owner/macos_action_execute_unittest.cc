// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_action_execute.h"

#include <limits>
#include <string_view>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

TEST(MacosActionReceiptTest, AppliesResultLimitAfterEscapingAndExactEpoch) {
  constexpr std::string_view kEvidence = R"({"title":"path\\folder"})";
  constexpr auto kEpoch = std::numeric_limits<uint64_t>::max();
  const auto receipt = base::DictValue().Set("observation", kEvidence);
  constexpr std::string_view kEncoded =
      R"({"observation":"{\"title\":\"path\\\\folder\"}","tcc_epoch":18446744073709551615})";

  const auto fitting =
      internal::EncodeMacosActionReceipt(receipt, kEpoch, kEncoded.size());
  ASSERT_TRUE(fitting);
  EXPECT_EQ(kEncoded, *fitting);

  const size_t smaller_result_limit = kEncoded.size() - 1;
  ASSERT_LT(kEvidence.size(), smaller_result_limit);
  EXPECT_FALSE(internal::EncodeMacosActionReceipt(receipt, kEpoch,
                                                 smaller_result_limit));
}

}  // namespace
}  // namespace magican::apps_owner
