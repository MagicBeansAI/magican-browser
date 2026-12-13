// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/workspace_session.h"

#include <string>

#include "base/unguessable_token.h"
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

constexpr char kRequest[] = "0f8e2b9c-4d1a-4c3b-9a7e-5b6c7d8e9f01";
constexpr char kOtherRequest[] = "1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d";

AuthorizedWorkspaceDetach Authorized() {
  return AuthorizedWorkspaceDetach{kRequest, Row(kOldSet)};
}

// The engine committed the detach but the reply never arrived (status 0). The
// window keeps its confirmed request; the general guard refuses the moved row,
// the exact retry reads it through the detach guard and gets the replayed
// receipt (workspace_registry.rs:569-578), and the old window may close only
// after the replacement opened.
TEST(WorkspaceDetachTest, CommittedDetachWithDroppedResponseIsRecovered) {
  WorkspaceDetachLedger ledger;
  const auto window = base::UnguessableToken::Create();
  ledger.Authorize(window, Authorized());
  EXPECT_FALSE(ledger.Settle(window, WorkspaceDetachOutcome::kNoReceipt));

  const auto kept = ledger.Find(window, Row(kOldSet));
  ASSERT_TRUE(kept);
  const WorkspaceRow moved = Row(kNewSet);
  EXPECT_FALSE(IsBoundWorkspaceRow(kept->binding, moved));
  EXPECT_TRUE(
      IsAuthorizedDetachRetry(*kept, kRequest, "side", kGeneration, kOldSet));
  EXPECT_TRUE(IsDetachRecoveryRow(*kept, moved));

  const auto replayed = ParseDetachedSignInSet(ReceiptJson());
  ASSERT_TRUE(replayed);
  EXPECT_TRUE(IsReceiptForDetach(kept->binding, *replayed));
  EXPECT_TRUE(IsDetachedWorkspaceRow(kept->binding, moved, *replayed));

  EXPECT_TRUE(ledger.Settle(window, WorkspaceDetachOutcome::kReopened));
  EXPECT_FALSE(ledger.Find(window, Row(kOldSet)));
}

// A valid receipt, but the new window did not open. The old window must not
// close, and the request stays so a retry replays the receipt and reopens.
TEST(WorkspaceDetachTest, FailedReopenKeepsTheOldWindowAndTheRequest) {
  WorkspaceDetachLedger ledger;
  const auto window = base::UnguessableToken::Create();
  ledger.Authorize(window, Authorized());
  EXPECT_TRUE(IsReceiptForDetach(Row(kOldSet), Receipt()));

  EXPECT_FALSE(ledger.Settle(window, WorkspaceDetachOutcome::kReopenFailed));
  const auto kept = ledger.Find(window, Row(kOldSet));
  ASSERT_TRUE(kept);
  EXPECT_EQ(*kept, Authorized());
  EXPECT_TRUE(IsDetachRecoveryRow(*kept, Row(kNewSet)));

  EXPECT_TRUE(ledger.Settle(window, WorkspaceDetachOutcome::kReopened));
  EXPECT_FALSE(ledger.Find(window, Row(kOldSet)));
}

TEST(WorkspaceDetachTest, EngineRefusalForgetsTheRequest) {
  WorkspaceDetachLedger ledger;
  const auto window = base::UnguessableToken::Create();
  ledger.Authorize(window, Authorized());
  EXPECT_FALSE(ledger.Settle(window, WorkspaceDetachOutcome::kRefused));
  EXPECT_FALSE(ledger.Find(window, Row(kOldSet)));
}

// The general stale-window rejection stays for everything but the exact
// confirmed retry.
TEST(WorkspaceDetachTest, StaleWindowRefusesAnyOtherRequest) {
  const auto authorized = Authorized();
  EXPECT_FALSE(IsAuthorizedDetachRetry(authorized, kOtherRequest, "side",
                                       kGeneration, kOldSet));
  EXPECT_FALSE(IsAuthorizedDetachRetry(authorized, kRequest, "work",
                                       kGeneration, kOldSet));
  EXPECT_FALSE(IsAuthorizedDetachRetry(authorized, kRequest, "side",
                                       "2026-12-02T10:00:00Z", kOldSet));
  EXPECT_FALSE(IsAuthorizedDetachRetry(authorized, kRequest, "side",
                                       kGeneration, kNewSet));
  EXPECT_FALSE(IsAuthorizedDetachRetry(AuthorizedWorkspaceDetach{}, "", "side",
                                       kGeneration, kOldSet));
  // A recreated workspace (new generation) or another row is never recovered.
  EXPECT_FALSE(
      IsDetachRecoveryRow(authorized, Row(kNewSet, "2026-12-02T10:00:00Z")));
  WorkspaceRow other = Row(kNewSet);
  other.id = "work";
  EXPECT_FALSE(IsDetachRecoveryRow(authorized, other));
  // The general guard accepts only the exact binding.
  EXPECT_TRUE(IsBoundWorkspaceRow(Row(kOldSet), Row(kOldSet)));
  EXPECT_FALSE(IsBoundWorkspaceRow(Row(kOldSet), Row(kNewSet)));
  EXPECT_FALSE(IsBoundWorkspaceRow(Row(kOldSet),
                                   Row(kOldSet, "2026-12-02T10:00:00Z")));
}

TEST(WorkspaceDetachTest, LedgerIsPerWindowAndPerBinding) {
  WorkspaceDetachLedger ledger;
  const auto window = base::UnguessableToken::Create();
  ledger.Authorize(window, Authorized());
  EXPECT_FALSE(ledger.Find(base::UnguessableToken::Create(), Row(kOldSet)));
  EXPECT_FALSE(ledger.Find(window, Row("other")));
  // A new confirmed gesture replaces the earlier request.
  ledger.Authorize(window,
                   AuthorizedWorkspaceDetach{kOtherRequest, Row(kOldSet)});
  EXPECT_EQ(ledger.Find(window, Row(kOldSet))->request_id, kOtherRequest);
  // An untagged window or an empty id is never recorded.
  ledger.Authorize(base::UnguessableToken(), Authorized());
  EXPECT_FALSE(ledger.Find(base::UnguessableToken(), Row(kOldSet)));
  ledger.Forget(window);
  EXPECT_FALSE(ledger.Find(window, Row(kOldSet)));
}

TEST(WorkspaceDetachTest, ReceiptMustMoveTheBindingsOwnRow) {
  EXPECT_FALSE(IsReceiptForDetach(Row("other"), Receipt()));
  EXPECT_FALSE(IsReceiptForDetach(Row(kOldSet, "2026-12-02T10:00:00Z"),
                                  Receipt()));
  EXPECT_FALSE(IsReceiptForDetach(
      Row(kOldSet), DetachedSignInSet{"side", kGeneration, kOldSet, kOldSet}));
}

}  // namespace
}  // namespace magican::startup
