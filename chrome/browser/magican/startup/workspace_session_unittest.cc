// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/workspace_session.h"

#include <string>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::startup {
namespace {

constexpr char kGeneration[] = "2026-12-01T10:00:00.123456Z";
constexpr char kOldSet[] = "personal";
constexpr char kNewSet[] = "0123456789abcdef0123456789abcdef";

WorkspaceRow Row(const std::string& set,
                 const std::string& generation = kGeneration) {
  return WorkspaceRow{"side", "Side", set, 0x7a5cf0, generation};
}

DetachedSignInSet Receipt() {
  return DetachedSignInSet{"side", kGeneration, kOldSet, kNewSet};
}

std::string ReceiptJson(const std::string& previous = kOldSet,
                        const std::string& set = kNewSet) {
  return std::string(R"({"workspace":"side","generation":")") + kGeneration +
         R"(","previous_sign_in_set":")" + previous +
         R"(","sign_in_set":")" + set + R"("})";
}

TEST(WorkspaceDetachTest, ParsesTheEngineReceipt) {
  EXPECT_EQ(ParseDetachedSignInSet(ReceiptJson()), Receipt());
}

TEST(WorkspaceDetachTest, RefusesAReceiptThatKeepsTheSameSet) {
  EXPECT_FALSE(ParseDetachedSignInSet(ReceiptJson(kOldSet, kOldSet)));
}

TEST(WorkspaceDetachTest, RefusesMissingExtraOrMalformedFields) {
  EXPECT_FALSE(ParseDetachedSignInSet("{}"));
  EXPECT_FALSE(ParseDetachedSignInSet("not json"));
  EXPECT_FALSE(ParseDetachedSignInSet(
      R"({"workspace":"side","generation":"g","sign_in_set":"abc"})"));
  std::string extra = ReceiptJson();
  extra.insert(extra.size() - 1, R"(,"token":"secret")");
  EXPECT_FALSE(ParseDetachedSignInSet(extra));
  EXPECT_FALSE(ParseDetachedSignInSet(ReceiptJson("Bad Set", kNewSet)));
}

TEST(WorkspaceDetachTest, ReopenAcceptsOnlyTheReceiptsRow) {
  EXPECT_TRUE(IsDetachedWorkspaceRow(Row(kOldSet), Row(kNewSet), Receipt()));
}

TEST(WorkspaceDetachTest, ReopenRefusesARowOnAnotherSetOrGeneration) {
  // The roster still shows the old set: the detach did not happen.
  EXPECT_FALSE(IsDetachedWorkspaceRow(Row(kOldSet), Row(kOldSet), Receipt()));
  // A later generation of the workspace is not the window's workspace.
  EXPECT_FALSE(IsDetachedWorkspaceRow(
      Row(kOldSet), Row(kNewSet, "2026-12-02T10:00:00Z"), Receipt()));
  // The window was bound to a different set than the receipt detached.
  EXPECT_FALSE(IsDetachedWorkspaceRow(Row("other"), Row(kNewSet), Receipt()));
}

TEST(WorkspaceDetachTest, ReopenRefusesAnotherWorkspacesRow) {
  WorkspaceRow other = Row(kNewSet);
  other.id = "work";
  EXPECT_FALSE(IsDetachedWorkspaceRow(Row(kOldSet), other, Receipt()));
}

}  // namespace
}  // namespace magican::startup
