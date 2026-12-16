// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/paired_sync_join_plan.h"
#include "chrome/browser/magican/welcome/paired_sync_join.h"

#include <optional>
#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_simple_task_runner.h"
#include "base/threading/platform_thread.h"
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

TEST(PairedJoinAttemptTest, RetirementBeforeAdmissionCannotSend) {
  auto attempt = base::MakeRefCounted<PairedJoinAttempt>();
  attempt->Retire();
  EXPECT_FALSE(attempt->TryAdmit());
  EXPECT_FALSE(attempt->may_have_written());
}

TEST(PairedJoinAttemptTest, AdmittedSendRemainsPossiblyWrittenAfterRetirement) {
  auto attempt = base::MakeRefCounted<PairedJoinAttempt>();
  EXPECT_TRUE(attempt->TryAdmit());
  attempt->Retire();
  EXPECT_TRUE(attempt->may_have_written());
  EXPECT_FALSE(attempt->TryAdmit());
}

TEST(PairedJoinAttemptTest, PriorAdmissionSurvivesLaterRetirement) {
  auto attempt = base::MakeRefCounted<PairedJoinAttempt>();
  EXPECT_TRUE(attempt->TryAdmit());
  EXPECT_TRUE(attempt->TryAdmit());
  attempt->Retire();
  EXPECT_TRUE(attempt->may_have_written());
  EXPECT_FALSE(attempt->TryAdmit());
}

TEST(PairedJoinAttemptTest, ChangedInstallationRetiresBeforeAdmission) {
  base::test::TaskEnvironment tasks;
  bool selected = false;
  auto attempt = base::MakeRefCounted<PairedJoinAttempt>();
  attempt->SetAdmissionGuard(
      base::SequencedTaskRunner::GetCurrentDefault(),
      base::BindLambdaForTesting([&] { return selected; }));
  EXPECT_FALSE(attempt->TryAdmit());
  EXPECT_TRUE(attempt->retired());
  EXPECT_FALSE(attempt->may_have_written());
  selected = true;
  EXPECT_FALSE(attempt->TryAdmit());
}

TEST(PairedJoinAttemptTest, WithheldAdmissionExpiresAndLateCallbackCannotAdmit) {
  auto runner = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  auto attempt = base::MakeRefCounted<PairedJoinAttempt>();
  attempt->SetAdmissionGuard(runner, base::BindRepeating([] { return true; }));
  bool admitted = true;
  std::thread worker([&] { admitted = attempt->TryAdmit(); });
  worker.join();
  EXPECT_FALSE(admitted);
  EXPECT_TRUE(attempt->retired());
  EXPECT_FALSE(attempt->may_have_written());
  EXPECT_TRUE(runner->HasPendingTask());
  runner->RunUntilIdle();
  EXPECT_FALSE(attempt->may_have_written());
}

TEST(PairedJoinAttemptTest, TimedOutLaterAdmissionKeepsPriorSendUncertain) {
  auto runner = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  auto attempt = base::MakeRefCounted<PairedJoinAttempt>();
  attempt->SetAdmissionGuard(runner, base::BindRepeating([] { return true; }));
  ASSERT_TRUE(attempt->TryAdmit());
  bool admitted = true;
  std::thread worker([&] { admitted = attempt->TryAdmit(); });
  worker.join();
  EXPECT_FALSE(admitted);
  EXPECT_TRUE(attempt->retired());
  EXPECT_TRUE(attempt->may_have_written());
  runner->RunUntilIdle();
  EXPECT_TRUE(attempt->may_have_written());
}

TEST(PairedJoinAttemptTest, GuardFinishingAfterDeadlineCannotAdmit) {
  auto runner = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  auto attempt = base::MakeRefCounted<PairedJoinAttempt>();
  std::atomic<bool> expired{false};
  const auto start = base::TimeTicks::Now();
  attempt->SetAdmissionClockForTesting(base::BindLambdaForTesting([&] {
    return start + (expired.load() ? base::Seconds(2) : base::TimeDelta());
  }), base::RepeatingClosure());
  attempt->SetAdmissionGuard(runner, base::BindLambdaForTesting([&] {
    expired.store(true);  // The guard begins before, and ends after, deadline.
    return true;
  }));
  bool admitted = true;
  std::thread worker([&] { admitted = attempt->TryAdmit(); });
  for (int i = 0; i < 500 && !runner->HasPendingTask(); ++i)
    base::PlatformThread::Sleep(base::Milliseconds(1));
  const bool queued = runner->HasPendingTask();
  runner->RunUntilIdle();
  worker.join();
  EXPECT_TRUE(queued);
  EXPECT_FALSE(admitted);
  EXPECT_TRUE(attempt->retired());
  EXPECT_FALSE(attempt->may_have_written());
}

TEST(PairedSyncJoinPlanTest, PipeStampMustBeCanonical) {
  EXPECT_TRUE(IsValidPairedPipeStamp(std::string(64, 'a')));
  EXPECT_FALSE(IsValidPairedPipeStamp(std::string(63, 'a')));
  EXPECT_FALSE(IsValidPairedPipeStamp(std::string(64, 'A')));
  EXPECT_FALSE(IsValidPairedPipeStamp(std::string(64, 'g')));
  // A replacement grant, even on the same device and server, must not be
  // used to interpret a missing receipt or replay the old request.
  EXPECT_TRUE(SamePairedPipeStamp(std::string(64, 'a'), std::string(64, 'a')));
  EXPECT_FALSE(SamePairedPipeStamp(std::string(64, 'a'), std::string(64, 'b')));
}

TEST(PairedSyncJoinPlanTest, RecoveryIgnoresMutableOfferDisplayState) {
  auto saved = Offer("ws_a", "work", "sp_11111111111111111111111111111111");
  auto current = saved.Clone();
  saved.FindDict("profile")->Set("joined", false);
  current.FindDict("profile")->Set("joined", true);
  current.FindDict("profile")->Set("label", "New label");
  current.Set("workspace_label", "Renamed workspace");
  EXPECT_TRUE(SameConfirmedPairedOffer(saved, current));
  current.FindDict("profile")->Set("confirmed", false);
  EXPECT_FALSE(SameConfirmedPairedOffer(saved, current));
  current.FindDict("profile")->Set("confirmed", true);
  current.FindDict("binding")->Set("sign_in_set", "other");
  EXPECT_FALSE(SameConfirmedPairedOffer(saved, current));
}

TEST(PairedSyncJoinPlanTest, RestartRequiresOriginalSelectionAndCode) {
  auto primary = Offer("ws_a", "work", "sp_11111111111111111111111111111111");
  primary.Set("pipe_stamp", std::string(64, 'a'));
  base::ListValue selected;
  selected.Append("ws_a");
  selected.Append("ws_b");
  auto plan = base::DictValue()
                  .Set("selected_workspaces", selected.Clone())
                  .Set("primary_offer", primary.Clone())
                  .Set("requires_verified_code", true);
  EXPECT_FALSE(CanResumePairedPlan(plan, selected, primary, false));
  EXPECT_TRUE(CanResumePairedPlan(plan, selected, primary, true));
  auto other_selection = selected.Clone();
  other_selection.Append("ws_c");
  EXPECT_FALSE(CanResumePairedPlan(plan, other_selection, primary, true));
  primary.Set("pipe_stamp", std::string(64, 'b'));
  EXPECT_FALSE(CanResumePairedPlan(plan, selected, primary, true));
  primary.Set("pipe_stamp", std::string(64, 'a'));
  primary.FindDict("profile")->Set("joined", true);
  EXPECT_TRUE(CanResumePairedPlan(plan, selected, primary, true));
}

TEST(PairedSyncJoinPlanTest, SecondaryAloneRequiresRestart) {
  EXPECT_TRUE(PairedJoinNeedsRestart(true, false));
  EXPECT_TRUE(PairedJoinNeedsRestart(false, true));
  EXPECT_FALSE(PairedJoinNeedsRestart(false, false));
}

TEST(PairedSyncJoinPlanTest, SharedLocalSetIgnoresWorkspaceGeneration) {
  auto first = Offer("one", "work", "sp_11111111111111111111111111111111", "7");
  auto second = Offer("two", "work", "sp_11111111111111111111111111111111", "8");
  EXPECT_TRUE(SamePairedLocalSet(first, second));
  second.FindDict("profile")->Set("id", "sp_22222222222222222222222222222222");
  EXPECT_FALSE(SamePairedLocalSet(first, second));
}

TEST(PairedSyncJoinPlanTest, RecoveryRejectsWholeMalformedPlanBeforeReplay) {
  auto first = Offer("ws_a", "work", "sp_11111111111111111111111111111111");
  auto second = Offer("ws_b", "work", "sp_11111111111111111111111111111111");
  first.Set("pipe_stamp", std::string(64, 'a'));
  second.Set("pipe_stamp", std::string(64, 'b'));
  auto row = [](base::DictValue offer, std::string id, bool primary) {
    return base::DictValue()
        .Set("attempt_id", std::move(id))
        .Set("workspace", *offer.FindString("workspace_id"))
        .Set("principal", *offer.FindString("principal"))
        .Set("origin", "https://engine.example/")
        .Set("sync_profile", *offer.FindDict("profile")->FindString("id"))
        .Set("binding", offer.FindDict("binding")->Clone())
        .Set("pipe_stamp", *offer.FindString("pipe_stamp"))
        .Set("server", "server").Set("peer", "peer").Set("device", "device")
        .Set("is_primary", primary).Set("offer", std::move(offer));
  };
  base::ListValue selected;
  selected.Append("ws_a");
  selected.Append("ws_b");
  base::ListValue rows;
  rows.Append(row(first.Clone(), "11111111-1111-4111-8111-111111111111", true));
  rows.Append(row(second.Clone(), "22222222-2222-4222-8222-222222222222", false));
  auto plan = base::DictValue().Set("primary_offer", first.Clone())
                               .Set("requires_verified_code", false)
                               .Set("bookmark_choices", base::DictValue())
                               .Set("set_modes", base::DictValue().Set("work", false))
                               .Set("attempts", std::move(rows));
  ASSERT_TRUE(ValidatePairedRecoveryRows(plan, selected));
  auto different_installation = plan.Clone();
  different_installation.FindList("attempts")->back().GetDict().Set("server", "replacement-server");
  EXPECT_FALSE(ValidatePairedRecoveryRows(different_installation, selected));
  EXPECT_TRUE(IsSelectedPairedOffer(plan, first));
  EXPECT_TRUE(IsSelectedPairedOffer(plan, second));
  auto replacement = second.Clone();
  replacement.Set("pipe_stamp", std::string(64, 'c'));
  EXPECT_FALSE(IsSelectedPairedOffer(plan, replacement));
  auto verified_choice = plan.Clone();
  verified_choice.Set("requires_verified_code", true);
  verified_choice.FindDict("set_modes")->Set("work", true);
  verified_choice.FindDict("bookmark_choices")->Set("work", "replace");
  EXPECT_TRUE(ValidatePairedRecoveryRows(verified_choice, selected));
  verified_choice.FindDict("bookmark_choices")->Set("work", "unknown");
  EXPECT_FALSE(ValidatePairedRecoveryRows(verified_choice, selected));
  auto malformed = plan.Clone();
  malformed.FindDict("bookmark_choices")->Set("work", "replace");
  EXPECT_FALSE(ValidatePairedRecoveryRows(malformed, selected));
  malformed = plan.Clone();
  malformed.FindDict("set_modes")->Set("work", true);
  EXPECT_FALSE(ValidatePairedRecoveryRows(malformed, selected));
  malformed = plan.Clone();
  malformed.FindDict("set_modes")->Remove("work");
  EXPECT_FALSE(ValidatePairedRecoveryRows(malformed, selected));
  malformed = plan.Clone();
  malformed.FindList("attempts")->back().GetDict().Set("is_primary", true);
  EXPECT_FALSE(ValidatePairedRecoveryRows(malformed, selected));
  malformed = plan.Clone();
  malformed.FindList("attempts")->back().GetDict().Set("attempt_id", "bad");
  EXPECT_FALSE(ValidatePairedRecoveryRows(malformed, selected));
  malformed = plan.Clone();
  malformed.FindList("attempts")->back().GetDict().Set("workspace", "ws_a");
  EXPECT_FALSE(ValidatePairedRecoveryRows(malformed, selected));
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
  auto deduplicated = ValidatePairedOffersBySignInSet(
      {Offer("ws_a", "work", "sp_11111111111111111111111111111111"),
       Offer("ws_a_alias", "work", "sp_11111111111111111111111111111111"),
       Offer("ws_b", "personal", "sp_22222222222222222222222222222222")});
  ASSERT_TRUE(deduplicated);
  ASSERT_EQ(deduplicated->size(), 3u);
  EXPECT_EQ(*(*deduplicated)[0].FindString("workspace_id"), "ws_a");
  EXPECT_EQ(*(*deduplicated)[1].FindString("workspace_id"), "ws_a_alias");
  EXPECT_EQ(*(*deduplicated)[2].FindString("workspace_id"), "ws_b");

  EXPECT_FALSE(ValidatePairedOffersBySignInSet(
      {Offer("ws_a", "work", "sp_11111111111111111111111111111111"),
       Offer("ws_a_alias", "work", "sp_33333333333333333333333333333333")}));
  auto distinct_generations = ValidatePairedOffersBySignInSet(
      {Offer("ws_a", "work", "sp_11111111111111111111111111111111", "7"),
       Offer("ws_a_alias", "work", "sp_11111111111111111111111111111111", "8"),
       Offer("ws_a_third", "work", "sp_11111111111111111111111111111111", "9")});
  ASSERT_TRUE(distinct_generations);
  EXPECT_EQ(distinct_generations->size(), 3u);
  EXPECT_FALSE(ValidatePairedOffersBySignInSet({}));
}

}  // namespace
}  // namespace magican::welcome
