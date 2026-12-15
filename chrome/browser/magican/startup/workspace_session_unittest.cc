// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/workspace_session.h"

#include <string>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/unguessable_token.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::startup {
namespace {

TEST(WorkspaceCircleTest, ConfiguredMachinesExposeOnlyDisplayFields) {
  const auto machines = base::JSONReader::ReadList(R"json([
    {"name":"here","is_self":true,"api_origin":"https://here.example"},
    {"name":"peer-1","is_self":false,"ui_origin":"https://peer.example",
     "workspace":"work","status":"online"},
    {"name":"-invalid","is_self":false},
    {"name":"unknown-scope"},
    {"name":"invalid-flag","is_self":"false"}
  ])json",
                                                   base::JSON_PARSE_RFC);
  const auto expected = base::JSONReader::ReadList(R"json([
    {"name":"here","is_self":true}, {"name":"peer-1","is_self":false}
  ])json",
                                                   base::JSON_PARSE_RFC);
  ASSERT_TRUE(machines);
  ASSERT_TRUE(expected);
  EXPECT_EQ(ProjectCircleEngineRows(*machines), *expected);
}

TEST(WorkspaceCircleTest, DisplaysOnlyOwnDesktopRowsInTheSelectedWorkspace) {
  auto roster = base::JSONReader::ReadDict(R"json({
    "principal": "owner",
    "workspace": "work",
    "devices": [
      {"principal":"owner","workspace":"work","device_id":"mac",
       "client_kind":"desktop","label":"Studio Mac","last_seen_ms":1760000000123,"last_synced_ms":1759999000123,
       "capabilities":["edge_client"],"peer_key":"identity"},
      {"principal":"owner","workspace":"home","device_id":"mac",
       "client_kind":"desktop","label":"Other workspace"},
      {"principal":"other","workspace":"work","device_id":"guest",
       "client_kind":"desktop","label":"Guest Mac"},
      {"principal":"owner","workspace":"work","device_id":"phone",
       "client_kind":"ios","label":"Phone"},
      {"principal":"owner","workspace":"work","device_id":"quiet",
       "client_kind":"desktop","label":"Quiet Mac","last_seen_ms":null,
       "last_synced_ms":-1}
    ]
  })json",
                                           base::JSON_PARSE_RFC);
  ASSERT_TRUE(roster);
  const Scope work{"owner", "work"};
  auto installs = ProjectCircleInstallRows(*roster, work);
  ASSERT_TRUE(installs);
  auto expected = base::JSONReader::ReadList(R"json([
    {"client_kind":"desktop","device_id":"mac","label":"Studio Mac",
     "last_seen_ms":1760000000123,"last_synced_ms":1759999000123},
    {"client_kind":"desktop","device_id":"quiet","label":"Quiet Mac"}
  ])json",
                                             base::JSON_PARSE_RFC);
  ASSERT_TRUE(expected);
  EXPECT_EQ(*installs, *expected);
  EXPECT_FALSE(ProjectCircleInstallRows(*roster, Scope{"owner", "home"}));
}

TEST(WorkspaceFreshSetRecoveryTest, UsesRosterPinAcrossSharingWorkspaces) {
  auto status = base::JSONReader::ReadDict(R"json({
    "binding_target": {"sign_in_set": "shared", "workspace_generation": "two"},
    "profiles": [{
      "id": "stable-hub",
      "sign_in_binding": {
        "sign_in_set": "shared", "workspace_generation": "one"
      },
      "members": [{"member": "local"}]
    }]
  })json", base::JSON_PARSE_RFC);
  ASSERT_TRUE(status);
  WorkspaceRow row{"new", "New", "shared", 0, "two"};
  EXPECT_FALSE(FreshSetRecoveryProfile(row, *status));

  row.sync_profile_id = "stable-hub";
  EXPECT_EQ(row.sync_profile_id, FreshSetRecoveryProfile(row, *status));
  row.sync_profile_id = "previous-hub";
  EXPECT_FALSE(FreshSetRecoveryProfile(row, *status));
  row.sync_profile_id = "stable-hub";
  row.generation = "old";
  EXPECT_FALSE(FreshSetRecoveryProfile(row, *status));
  row.generation = "two";

  auto& profile = (*status->FindList("profiles"))[0].GetDict();
  profile.FindDict("sign_in_binding")->Set("sign_in_set", "different");
  EXPECT_FALSE(FreshSetRecoveryProfile(row, *status));
  profile.FindDict("sign_in_binding")->Set("sign_in_set", "shared");
  status->FindList("profiles")->Append(profile.Clone());
  EXPECT_FALSE(FreshSetRecoveryProfile(row, *status));
}

WorkspaceRoster MigrationRoster() {
  WorkspaceRoster roster;
  roster.rows = {
      {"own", "Own", "set-own", 1, "generation-own"},
      {"shared", "Shared", "set-shared", 2, "generation-shared"},
  };
  return roster;
}

std::string Confirmation() {
  return base::WriteJson(base::DictValue()
                             .Set("expected_source_generation", "generation-own")
                             .Set("expected_source_set", "set-own")
                             .Set("expected_destination_generation", "generation-shared")
                             .Set("expected_destination_set", "set-shared")
                             .Set("confirm_retire_own_set", true))
      .value();
}

TEST(WorkspaceSignInMigrationTest, ExactSnapshotsMatch) {
  EXPECT_TRUE(WorkspaceSignInConfirmationMatchesRows(
      MigrationRoster(), "own", "shared", Confirmation()));
}

TEST(WorkspaceSignInMigrationTest, DestinationSetDriftIsRefused) {
  auto body = base::JSONReader::ReadDict(Confirmation(), base::JSON_PARSE_RFC);
  body->Set("expected_destination_set", "another-set");
  EXPECT_FALSE(WorkspaceSignInConfirmationMatchesRows(
      MigrationRoster(), "own", "shared", base::WriteJson(*body).value()));
}

TEST(WorkspaceSignInMigrationTest, ExplicitConfirmationIsRequired) {
  auto body = base::JSONReader::ReadDict(Confirmation(), base::JSON_PARSE_RFC);
  body->Set("confirm_retire_own_set", false);
  EXPECT_FALSE(WorkspaceSignInConfirmationMatchesRows(
      MigrationRoster(), "own", "shared", base::WriteJson(*body).value()));
}

TEST(WorkspaceSignInMigrationTest, SupportsOnlyExactConfirmationOnReplay) {
  auto roster = MigrationRoster();
  roster.rows[0].sign_in_set = "set-shared";
  EXPECT_TRUE(WorkspaceSignInConfirmationMatchesRows(roster, "own", "shared",
                                                     Confirmation()));
  roster.rows[1].generation = "replacement-generation";
  EXPECT_FALSE(WorkspaceSignInConfirmationMatchesRows(roster, "own", "shared",
                                                      Confirmation()));
}

TEST(WorkspaceSignInMigrationTest, RecoveryPinsBothRowsAndUnusedOldSet) {
  auto roster = MigrationRoster();
  const WorkspaceSignInMigration receipt{200,
                                         "own",
                                         "shared",
                                         "generation-own",
                                         "set-own",
                                         "set-shared",
                                         "generation-shared",
                                         "2026-12-30T00:00:00Z"};
  EXPECT_FALSE(WorkspaceSignInMigrationMatchesRows(roster, receipt));
  roster.rows[0].sign_in_set = "set-shared";
  EXPECT_TRUE(WorkspaceSignInMigrationMatchesRows(roster, receipt));

  auto recreated = roster;
  recreated.rows[1].generation = "replacement-generation";
  EXPECT_FALSE(WorkspaceSignInMigrationMatchesRows(recreated, receipt));
  recreated = roster;
  recreated.rows[0].generation = "replacement-generation";
  EXPECT_FALSE(WorkspaceSignInMigrationMatchesRows(recreated, receipt));

  roster.rows.push_back({"other", "Other", "set-own", 3, "generation-other"});
  EXPECT_FALSE(WorkspaceSignInMigrationMatchesRows(roster, receipt));
}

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
         R"(","previous_sign_in_set":")" + previous + R"(","sign_in_set":")" +
         set + R"("})";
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
  EXPECT_EQ(ledger.Authorize(window, Authorized()), Authorized());
  EXPECT_FALSE(
      ledger.Settle(window, kRequest, WorkspaceDetachOutcome::kNoReceipt));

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

  EXPECT_TRUE(
      ledger.Settle(window, kRequest, WorkspaceDetachOutcome::kReopened));
  EXPECT_FALSE(ledger.Find(window, Row(kOldSet)));
}

// A valid receipt, but the new window did not open. The old window must not
// close, and the request stays so a retry replays the receipt and reopens.
TEST(WorkspaceDetachTest, FailedReopenKeepsTheOldWindowAndTheRequest) {
  WorkspaceDetachLedger ledger;
  const auto window = base::UnguessableToken::Create();
  EXPECT_EQ(ledger.Authorize(window, Authorized()), Authorized());
  EXPECT_TRUE(IsReceiptForDetach(Row(kOldSet), Receipt()));

  EXPECT_FALSE(
      ledger.Settle(window, kRequest, WorkspaceDetachOutcome::kReopenFailed));
  const auto kept = ledger.Find(window, Row(kOldSet));
  ASSERT_TRUE(kept);
  EXPECT_EQ(*kept, Authorized());
  EXPECT_TRUE(IsDetachRecoveryRow(*kept, Row(kNewSet)));
  // The retry starts a new round trip with the same request.
  EXPECT_EQ(ledger.Authorize(window, Authorized()), Authorized());

  EXPECT_TRUE(
      ledger.Settle(window, kRequest, WorkspaceDetachOutcome::kReopened));
  EXPECT_FALSE(ledger.Find(window, Row(kOldSet)));
}

TEST(WorkspaceDetachTest, EngineRefusalForgetsTheRequest) {
  WorkspaceDetachLedger ledger;
  const auto window = base::UnguessableToken::Create();
  EXPECT_EQ(ledger.Authorize(window, Authorized()), Authorized());
  EXPECT_FALSE(
      ledger.Settle(window, kRequest, WorkspaceDetachOutcome::kRefused));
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
  EXPECT_FALSE(
      IsBoundWorkspaceRow(Row(kOldSet), Row(kOldSet, "2026-12-02T10:00:00Z")));
}

TEST(WorkspaceDetachTest, LedgerIsPerWindowAndPerBinding) {
  WorkspaceDetachLedger ledger;
  const auto window = base::UnguessableToken::Create();
  EXPECT_EQ(ledger.Authorize(window, Authorized()), Authorized());
  EXPECT_FALSE(ledger.Find(base::UnguessableToken::Create(), Row(kOldSet)));
  EXPECT_FALSE(ledger.Find(window, Row("other")));
  // Another window has its own request.
  const auto other_window = base::UnguessableToken::Create();
  const AuthorizedWorkspaceDetach other{kOtherRequest, Row(kOldSet)};
  EXPECT_EQ(ledger.Authorize(other_window, other), other);
  EXPECT_EQ(ledger.Find(window, Row(kOldSet))->request_id, kRequest);
  // A request recorded for another binding is never overwritten or replayed.
  EXPECT_TRUE(ledger.Settle(other_window, kOtherRequest,
                            WorkspaceDetachOutcome::kReopened));
  EXPECT_FALSE(
      ledger.Settle(window, kRequest, WorkspaceDetachOutcome::kNoReceipt));
  EXPECT_FALSE(ledger.Authorize(
      window, AuthorizedWorkspaceDetach{kOtherRequest, Row("other")}));
  EXPECT_EQ(ledger.Find(window, Row(kOldSet))->request_id, kRequest);
  // An untagged window or an empty id is never recorded.
  EXPECT_FALSE(ledger.Authorize(base::UnguessableToken(), Authorized()));
  EXPECT_FALSE(ledger.Find(base::UnguessableToken(), Row(kOldSet)));
  EXPECT_FALSE(ledger.Authorize(base::UnguessableToken::Create(),
                                AuthorizedWorkspaceDetach{"", Row(kOldSet)}));
  ledger.Forget(window);
  EXPECT_FALSE(ledger.Find(window, Row(kOldSet)));
}

// X2 r2: two confirmations from the same window. A is recorded and sent; B
// read the same old roster and tries to start while A runs, and again after
// A's reply was lost. The engine committed A, so B's own id would get 409 for
// the old set. B must never replace A, and no outcome for B's id may clear A:
// A's receipt stays recoverable with A's id.
TEST(WorkspaceDetachTest, LaterConfirmationNeverDiscardsAnUnresolvedReceipt) {
  WorkspaceDetachLedger ledger;
  const auto window = base::UnguessableToken::Create();
  const AuthorizedWorkspaceDetach b{kOtherRequest, Row(kOldSet)};

  // A starts.
  EXPECT_EQ(ledger.Authorize(window, Authorized()), Authorized());
  // B tries to start while A runs: refused, nothing is sent, A is kept.
  EXPECT_FALSE(ledger.Authorize(window, b));
  EXPECT_EQ(ledger.Find(window, Row(kOldSet)), Authorized());

  // The engine commits A; A's reply is lost.
  EXPECT_FALSE(
      ledger.Settle(window, kRequest, WorkspaceDetachOutcome::kNoReceipt));

  // A 409 (or any outcome) reported for B's id changes nothing.
  EXPECT_FALSE(
      ledger.Settle(window, kOtherRequest, WorkspaceDetachOutcome::kRefused));
  EXPECT_FALSE(
      ledger.Settle(window, kOtherRequest, WorkspaceDetachOutcome::kReopened));
  EXPECT_EQ(ledger.Find(window, Row(kOldSet)), Authorized());

  // B tries to start again: it replays A, never its own id.
  const auto sent = ledger.Authorize(window, b);
  ASSERT_TRUE(sent);
  EXPECT_EQ(sent->request_id, kRequest);
  EXPECT_EQ(ledger.Find(window, Row(kOldSet)), Authorized());
  // ...and while that replay runs, nothing else starts.
  EXPECT_FALSE(ledger.Authorize(window, b));
  EXPECT_FALSE(ledger.Authorize(window, Authorized()));

  // A's receipt is recoverable: the exact retry of A reads the moved row and
  // the replayed receipt answers this window's binding.
  const auto kept = ledger.Find(window, Row(kOldSet));
  ASSERT_TRUE(kept);
  EXPECT_TRUE(
      IsAuthorizedDetachRetry(*kept, kRequest, "side", kGeneration, kOldSet));
  EXPECT_FALSE(IsAuthorizedDetachRetry(*kept, kOtherRequest, "side",
                                       kGeneration, kOldSet));
  EXPECT_TRUE(IsDetachRecoveryRow(*kept, Row(kNewSet)));
  const auto replayed = ParseDetachedSignInSet(ReceiptJson());
  ASSERT_TRUE(replayed);
  EXPECT_TRUE(IsReceiptForDetach(kept->binding, *replayed));

  // Only A's own id settles it.
  EXPECT_TRUE(
      ledger.Settle(window, kRequest, WorkspaceDetachOutcome::kReopened));
  EXPECT_FALSE(ledger.Find(window, Row(kOldSet)));
  // Once settled, a fresh confirmation is recorded normally.
  EXPECT_EQ(ledger.Authorize(window, b), b);
}

TEST(WorkspaceDetachTest, ReceiptMustMoveTheBindingsOwnRow) {
  EXPECT_FALSE(IsReceiptForDetach(Row("other"), Receipt()));
  EXPECT_FALSE(
      IsReceiptForDetach(Row(kOldSet, "2026-12-02T10:00:00Z"), Receipt()));
  EXPECT_FALSE(IsReceiptForDetach(
      Row(kOldSet), DetachedSignInSet{"side", kGeneration, kOldSet, kOldSet}));
}

}  // namespace
}  // namespace magican::startup
