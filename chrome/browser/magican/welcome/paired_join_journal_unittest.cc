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
