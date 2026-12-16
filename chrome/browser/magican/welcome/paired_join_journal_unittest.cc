// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/paired_join_journal.h"

#include <sys/stat.h>

#include <utility>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_writer.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::welcome {
namespace {
TEST(PairedJoinJournalTest, NeverReplacesOrClearsAnotherAttempt) {
  base::ScopedTempDir profile;
  ASSERT_TRUE(profile.CreateUniqueTempDir());
  EXPECT_EQ(ReadPairedJoinJournal(profile.GetPath()).state,
            PairedJournalState::kAbsent);
  ASSERT_TRUE(CreatePairedJoinJournal(profile.GetPath(), "attempt-a"));
  EXPECT_FALSE(CreatePairedJoinJournal(profile.GetPath(), "attempt-b"));
  auto saved = ReadPairedJoinJournal(profile.GetPath());
  ASSERT_EQ(saved.state, PairedJournalState::kPresent);
  EXPECT_EQ(saved.record, "attempt-a");
  EXPECT_FALSE(ClearPairedJoinJournal(profile.GetPath(), "attempt-b"));
  EXPECT_TRUE(ClearPairedJoinJournal(profile.GetPath(), "attempt-a"));
  EXPECT_EQ(ReadPairedJoinJournal(profile.GetPath()).state,
            PairedJournalState::kAbsent);
}

TEST(PairedJoinJournalTest, CompletionRetainsExactAttemptAcrossFinalRemoval) {
  base::ScopedTempDir profile;
  ASSERT_TRUE(profile.CreateUniqueTempDir());
  ASSERT_TRUE(CreatePairedJoinJournal(profile.GetPath(), "attempt-a"));
  EXPECT_FALSE(CompletePairedJoinJournal(profile.GetPath(), "attempt-b"));
  EXPECT_EQ(ReadPairedJoinJournal(profile.GetPath()).state, PairedJournalState::kPresent);
  ASSERT_TRUE(CompletePairedJoinJournal(profile.GetPath(), "attempt-a"));
  const auto after_removal = ReadPairedJoinJournal(profile.GetPath());
  EXPECT_EQ(after_removal.state, PairedJournalState::kCompleted);
  EXPECT_EQ(after_removal.record, "attempt-a");
  EXPECT_TRUE(CompletePairedJoinJournal(profile.GetPath(), "attempt-a"));
  EXPECT_FALSE(CompletePairedJoinJournal(profile.GetPath(), "attempt-b"));
  EXPECT_FALSE(DiscardCompletedPairedJoinJournal(profile.GetPath(), "attempt-b"));
  ASSERT_TRUE(DiscardCompletedPairedJoinJournal(profile.GetPath(), "attempt-a"));
  EXPECT_EQ(ReadPairedJoinJournal(profile.GetPath()).state, PairedJournalState::kAbsent);
  ASSERT_TRUE(CreatePairedJoinJournal(profile.GetPath(), "attempt-b"));
  EXPECT_EQ(ReadPairedJoinJournal(profile.GetPath()).record, "attempt-b");
  ASSERT_TRUE(CompletePairedJoinJournal(profile.GetPath(), "attempt-b"));
  EXPECT_EQ(ReadPairedJoinJournal(profile.GetPath()).record, "attempt-b");
}

TEST(PairedJoinJournalTest, RestartRetainsPlanUntilAllProfilesAreDurable) {
  base::ScopedTempDir owner;
  base::ScopedTempDir first;
  base::ScopedTempDir second;
  base::ScopedTempDir user_data;
  ASSERT_TRUE(owner.CreateUniqueTempDir());
  ASSERT_TRUE(first.CreateUniqueTempDir());
  ASSERT_TRUE(second.CreateUniqueTempDir());
  ASSERT_TRUE(user_data.CreateUniqueTempDir());
  // Both remote receipts are already committed; primary local staging has
  // not yet completed at the simulated process boundary.
  const std::string plan = R"({"requires_verified_code":true,"attempts":[{"attempt_id":"secondary","is_primary":false},{"attempt_id":"primary","is_primary":true}]})";
  ASSERT_TRUE(CreatePairedJoinJournal(owner.GetPath(), plan));
  // A fresh read represents restart after the remote receipts, before the
  // last profile preference write has completed.
  const auto after_restart = ReadPairedJoinJournal(owner.GetPath());
  ASSERT_EQ(after_restart.state, PairedJournalState::kPresent);
  EXPECT_EQ(after_restart.record, plan);
  const auto pending = base::DictValue().Set("workspace", "work");
  std::vector<PairedJoinPrefExpectation> expected;
  expected.push_back({first.GetPath(), "sp_1", pending.Clone()});
  expected.push_back({second.GetPath(), "sp_1", pending.Clone()});
  constexpr char prefs[] = R"({"magican":{"sync":{"profile_id":"sp_1","route":"pipe","paired_bookmark_join":{"workspace":"work"},"pipe_scope":{"workspace":"work"}}},"sync":{"enable_local_sync_backend":true}})";
  ASSERT_TRUE(base::WriteFile(first.GetPath().AppendASCII("Preferences"), prefs));
  EXPECT_FALSE(VerifyAllPairedJoinPrefs(expected));
  EXPECT_EQ(ReadPairedJoinJournal(owner.GetPath()).record, plan);
  ASSERT_TRUE(base::WriteFile(second.GetPath().AppendASCII("Preferences"), prefs));
  EXPECT_TRUE(VerifyAllPairedJoinPrefs(expected));
  EXPECT_FALSE(VerifyPairedJoinPrefs(second.GetPath(), "sp_other", pending));
  EXPECT_FALSE(VerifyPairedJoinMapping(user_data.GetPath(), "ada/work", "Profile 1"));
  EXPECT_FALSE(VerifyPairedJoinResume(owner.GetPath()));
  ASSERT_TRUE(base::WriteFile(user_data.GetPath().AppendASCII("Local State"),
      R"({"magican":{"workspaces":{"sign_in_profiles":{"ada/work":"Profile 1"}}}})"));
  ASSERT_TRUE(base::WriteFile(owner.GetPath().AppendASCII("Preferences"),
      R"({"magican":{"sync":{"resume_paired_join_plan":true}}})"));
  EXPECT_TRUE(VerifyPairedJoinMapping(user_data.GetPath(), "ada/work", "Profile 1"));
  EXPECT_FALSE(VerifyPairedJoinMapping(user_data.GetPath(), "ada/work", "Profile 2"));
  EXPECT_TRUE(VerifyPairedJoinResume(owner.GetPath()));
  EXPECT_TRUE(ClearPairedJoinJournal(owner.GetPath(), after_restart.record));
  EXPECT_EQ(ReadPairedJoinJournal(owner.GetPath()).state,
            PairedJournalState::kAbsent);
}

TEST(PairedJoinJournalTest, CompletedStageRequiresExactAttemptAndScope) {
  base::ScopedTempDir profile;
  base::ScopedTempDir other_profile;
  ASSERT_TRUE(profile.CreateUniqueTempDir());
  ASSERT_TRUE(other_profile.CreateUniqueTempDir());
  const auto file = profile.GetPath().AppendASCII("Preferences");
  const auto other_file = other_profile.GetPath().AppendASCII("Preferences");
  const auto scope = base::DictValue()
                         .Set("workspace", "work")
                         .Set("device", "paired-device")
                         .Set("mapping", "owner/work");
  constexpr char kSyncId[] = "sp_22222222222222222222222222222222";
  constexpr char kAttempt[] = "11111111-1111-4111-8111-111111111111";
  constexpr char kOtherAttempt[] = "22222222-2222-4222-8222-222222222222";

  base::DictValue prefs;
  prefs.SetByDottedPath("magican.sync.profile_id", kSyncId);
  prefs.SetByDottedPath("magican.sync.route", "pipe");
  prefs.SetByDottedPath("magican.sync.pipe_scope", scope.Clone());
  prefs.SetByDottedPath("sync.enable_local_sync_backend", true);
  prefs.SetByDottedPath("magican.sync.bookmarks", true);

  const auto write = [](const base::FilePath& path,
                        const base::DictValue& data) {
    const auto serialized = base::WriteJson(data);
    return serialized && base::WriteFile(path, *serialized);
  };
  const auto verify_completed = [&] {
    return VerifyCompletedPairedJoinPrefs(profile.GetPath(), kSyncId, scope,
                                          kAttempt);
  };
  const auto complete = [&](const char* attempt) {
    prefs.SetByDottedPath("magican.sync.completed_paired_bookmark_join",
                          base::DictValue()
                              .Set("pending", scope.Clone())
                              .Set("attempt", attempt));
  };

  // Staged preferences survive restart but do not prove the bookmark merge
  // completed. A stale completion must not make the staged write settle.
  prefs.SetByDottedPath("magican.sync.paired_bookmark_join", scope.Clone());
  ASSERT_TRUE(write(file, prefs));
  EXPECT_TRUE(VerifyPairedJoinPrefs(profile.GetPath(), kSyncId, scope));
  EXPECT_FALSE(verify_completed());
  complete(kAttempt);
  ASSERT_TRUE(write(file, prefs));
  EXPECT_FALSE(verify_completed());

  prefs.RemoveByDottedPath("magican.sync.paired_bookmark_join");
  complete(kOtherAttempt);
  ASSERT_TRUE(write(file, prefs));
  EXPECT_FALSE(verify_completed());
  complete(kAttempt);
  auto changed_scope = scope.Clone();
  changed_scope.Set("device", "replacement-device");
  prefs.SetByDottedPath("magican.sync.pipe_scope", std::move(changed_scope));
  ASSERT_TRUE(write(file, prefs));
  EXPECT_FALSE(verify_completed());

  prefs.SetByDottedPath("magican.sync.pipe_scope", scope.Clone());
  prefs.SetByDottedPath("magican.sync.bookmarks", false);
  ASSERT_TRUE(write(file, prefs));
  EXPECT_FALSE(verify_completed());
  prefs.SetByDottedPath("magican.sync.bookmarks", true);
  ASSERT_TRUE(write(file, prefs));
  EXPECT_TRUE(verify_completed());

  // A second set's incomplete state can coexist on disk with the first
  // completion across a restart. A later retry proves each independently.
  auto other_scope = scope.Clone();
  other_scope.Set("workspace", "personal").Set("mapping", "owner/personal");
  auto other_prefs = prefs.Clone();
  constexpr char kOtherSyncId[] = "sp_11111111111111111111111111111111";
  other_prefs.SetByDottedPath("magican.sync.profile_id", kOtherSyncId);
  other_prefs.SetByDottedPath("magican.sync.pipe_scope", other_scope.Clone());
  other_prefs.RemoveByDottedPath("magican.sync.completed_paired_bookmark_join");
  other_prefs.SetByDottedPath("magican.sync.paired_bookmark_join",
                              other_scope.Clone());
  ASSERT_TRUE(write(other_file, other_prefs));
  EXPECT_TRUE(verify_completed());
  EXPECT_TRUE(VerifyPairedJoinPrefs(other_profile.GetPath(), kOtherSyncId,
                                    other_scope));
  EXPECT_FALSE(VerifyCompletedPairedJoinPrefs(
      other_profile.GetPath(), kOtherSyncId, other_scope, kOtherAttempt));

  other_prefs.RemoveByDottedPath("magican.sync.paired_bookmark_join");
  other_prefs.SetByDottedPath("magican.sync.completed_paired_bookmark_join",
                              base::DictValue()
                                  .Set("pending", other_scope.Clone())
                                  .Set("attempt", kOtherAttempt));
  ASSERT_TRUE(write(other_file, other_prefs));
  EXPECT_TRUE(verify_completed());
  EXPECT_TRUE(VerifyCompletedPairedJoinPrefs(
      other_profile.GetPath(), kOtherSyncId, other_scope, kOtherAttempt));
}

TEST(PairedJoinJournalTest,
     FailedCompletionRenameKeepsPublishedAttemptForRetry) {
  base::ScopedTempDir profile;
  ASSERT_TRUE(profile.CreateUniqueTempDir());
  constexpr char kPlan[] = R"({"attempt_id":"verified-attempt"})";
  ASSERT_TRUE(CreatePairedJoinJournal(profile.GetPath(), kPlan));
  const auto path = profile.GetPath().AppendASCII("MagicanPairedJoinPending.json");

  // On macOS an owner-immutable file remains readable but rename fails.
  // Reset the flag even if an assertion aborts, before TempDir cleanup.
  ASSERT_EQ(0, chflags(path.value().c_str(), UF_IMMUTABLE));
  base::ScopedClosureRunner allow_removal(base::BindOnce(
      [](base::FilePath file) { EXPECT_EQ(0, chflags(file.value().c_str(), 0)); },
      path));

  EXPECT_FALSE(CompletePairedJoinJournal(profile.GetPath(), kPlan));
  const auto retained = ReadPairedJoinJournal(profile.GetPath());
  ASSERT_EQ(retained.state, PairedJournalState::kPresent);
  EXPECT_EQ(retained.record, kPlan);

  allow_removal.RunAndReset();
  EXPECT_TRUE(CompletePairedJoinJournal(profile.GetPath(), kPlan));
  EXPECT_EQ(ReadPairedJoinJournal(profile.GetPath()).state,
            PairedJournalState::kCompleted);
}

TEST(PairedJoinJournalTest, EmptyOrUntrustedRecordsFailClosed) {
  base::ScopedTempDir profile;
  ASSERT_TRUE(profile.CreateUniqueTempDir());
  EXPECT_FALSE(CreatePairedJoinJournal(profile.GetPath(), ""));
  const auto marker = profile.GetPath().AppendASCII("MagicanPairedJoinPending.json");
  ASSERT_TRUE(base::CreateSymbolicLink(profile.GetPath().AppendASCII("missing"),
                                       marker));
  EXPECT_EQ(ReadPairedJoinJournal(profile.GetPath()).state,
            PairedJournalState::kError);
  EXPECT_FALSE(CreatePairedJoinJournal(profile.GetPath(), "replacement"));
}
}  // namespace
}  // namespace magican::welcome
