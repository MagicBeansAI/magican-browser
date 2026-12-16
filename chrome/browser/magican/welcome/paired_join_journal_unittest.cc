// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/paired_join_journal.h"

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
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
      R"({"magican":{"sync":{"resume_paired_bookmark_join":true}}})"));
  EXPECT_TRUE(VerifyPairedJoinMapping(user_data.GetPath(), "ada/work", "Profile 1"));
  EXPECT_FALSE(VerifyPairedJoinMapping(user_data.GetPath(), "ada/work", "Profile 2"));
  EXPECT_TRUE(VerifyPairedJoinResume(owner.GetPath()));
  EXPECT_TRUE(ClearPairedJoinJournal(owner.GetPath(), after_restart.record));
  EXPECT_EQ(ReadPairedJoinJournal(owner.GetPath()).state,
            PairedJournalState::kAbsent);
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
