// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_authority_control.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

TEST(AndroidAuthorityControlTest, CanceledDisplayCannotWriteAnchorOrJournal) {
  const auto display = base::DictValue()
                           .Set("proposal_id", "proposal:phone")
                           .Set("owner_generation", "2")
                           .Set("display_digest", "exact-digest");
  const auto confirmation = base::DictValue()
                                .Set("proposalId", "proposal:phone")
                                .Set("ownerGeneration", "2")
                                .Set("displayDigest", "exact-digest");
  ASSERT_TRUE(internal::MatchesAndroidReview(display, confirmation, false));

  // Keep the old confirmation to exercise the race from a second view that
  // did not see cancellation. The engine rejects the canceled proposal even
  // though this confirmation still matches its local display.
  unsigned generation = 1;
  std::string journal;
  const auto result = internal::CommitAdmittedAndroidDecision(
      base::unexpected(std::string("android_owner_proposal_changed")), [&] {
        generation = 2;
        journal = "signed receipt";
        return base::DictValue().Set("ok", true);
      });
  EXPECT_EQ(result.FindBool("ok"), false);
  EXPECT_EQ(generation, 1u);
  EXPECT_TRUE(journal.empty());
}

TEST(AndroidAuthorityControlTest,
     ReusedRecoveryChallengeCannotChangeLocalHead) {
  auto display = base::DictValue()
                     .Set("recovery_nonce", "recovery:fixture")
                     .Set("display_digest", "server-digest")
                     .Set("local_owner_generation", "2")
                     .Set("local_latest_receipt_digest", "first-receipt");
  const auto first = base::DictValue()
                         .Set("nonce", "recovery:fixture")
                         .Set("displayDigest", "server-digest")
                         .Set("localGeneration", "2")
                         .Set("localReceiptDigest", "first-receipt");
  ASSERT_TRUE(internal::MatchesAndroidReview(display, first, true));

  display.Set("local_owner_generation", "3");
  display.Set("local_latest_receipt_digest", "next-receipt");
  EXPECT_FALSE(internal::MatchesAndroidReview(display, first, true));
  auto next = first.Clone();
  next.Set("localGeneration", "3");
  EXPECT_FALSE(internal::MatchesAndroidReview(display, next, true));
  next.Set("localReceiptDigest", "next-receipt");
  EXPECT_TRUE(internal::MatchesAndroidReview(display, next, true));
}

TEST(AndroidAuthorityControlTest,
     RecoveringAReboundEngineKeepsReceiptUntilAck) {
  const internal::AndroidDeliveryIdentity decision{
      "http://127.0.0.1:3002", "2", "committed-receipt", "committed-receipt"};
  const internal::AndroidDeliveryIdentity recovery{
      decision.origin, "2", "committed-receipt", "signed-recovery"};
  auto journal = base::DictValue()
                     .Set("decision", "retained-signed-receipt")
                     .Set("recovery", "separately-signed-snapshot");

  // A lost receipt ACK is followed by a completed identity rebind. The
  // engine refuses recovery if the durable paired target no longer matches.
  EXPECT_FALSE(internal::ClearRecoveredAndroidDecision(
      R"({"error":"android_owner_recovery_requires_matching_pairing"})",
      decision, recovery, journal));
  EXPECT_TRUE(journal.contains("decision"));
  EXPECT_TRUE(journal.contains("recovery"));

  constexpr std::string_view kAck =
      R"({"owner_generation":2,"latest_receipt_digest":"committed-receipt",)"
      R"("accepted_receipt_digest":"signed-recovery","target_ref":null,"review_generation":null})";
  auto other_origin = recovery;
  other_origin.origin = "http://127.0.0.1:3003";
  EXPECT_FALSE(internal::ClearRecoveredAndroidDecision(kAck, decision,
                                                       other_origin, journal));
  auto other_receipt = decision;
  other_receipt.latest_digest = "another-receipt";
  EXPECT_FALSE(internal::ClearRecoveredAndroidDecision(kAck, other_receipt,
                                                       recovery, journal));
  EXPECT_TRUE(journal.contains("decision"));

  // The rebound engine acknowledges this exact head only after pairing
  // matches. Both journals then clear in the same atomic replacement.
  EXPECT_TRUE(internal::ClearRecoveredAndroidDecision(kAck, decision, recovery,
                                                      journal));
  EXPECT_TRUE(journal.empty());
}

}  // namespace
}  // namespace magican::apps_owner
