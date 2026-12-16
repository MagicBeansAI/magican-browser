// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_JOIN_JOURNAL_H_
#define CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_JOIN_JOURNAL_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/values.h"

namespace magican::welcome {

// Blocking operations on the owning profile's local-only join journal. A
// damaged or unreadable journal is an error, never an absent attempt.
enum class PairedJournalState { kAbsent, kPresent, kCompleted, kError };
struct PairedJournalRead {
  PairedJournalState state = PairedJournalState::kError;
  std::string record;
};
PairedJournalRead ReadPairedJoinJournal(const base::FilePath& profile);
// Publishes exactly once and synchronizes the file and directory. Existing
// (even malformed) state is never overwritten.
bool CreatePairedJoinJournal(const base::FilePath& profile,
                             std::string_view record);
// Before any mutating replay, synchronize the exact published record and its
// directory while holding the same lock used for creation and completion.
bool VerifyDurablePairedJoinJournal(const base::FilePath& profile,
                                    std::string_view expected);
base::ScopedClosureRunner OverrideJoinPublicationSyncForTesting(
    base::RepeatingCallback<bool()> allow_sync);
// After CommitPendingWrite, verify and fsync the exact staged profile file.
// A failed write, changed tuple, symlink or oversized file refuses settlement.
bool VerifyPairedJoinPrefs(const base::FilePath& profile,
                           std::string_view sync_id,
                           const base::DictValue& expected_pending);
bool VerifyCompletedPairedJoinPrefs(const base::FilePath& profile,
                                    std::string_view sync_id,
                                    const base::DictValue& expected_pending,
                                    std::string_view attempt_id);
struct PairedJoinPrefExpectation {
  base::FilePath profile;
  std::string sync_id;
  base::DictValue pending;
};
bool VerifyAllPairedJoinPrefs(
    const std::vector<PairedJoinPrefExpectation>& expected);
bool VerifyPairedJoinMapping(const base::FilePath& user_data,
                             std::string_view key,
                             std::string_view directory);
bool VerifyPairedJoinResume(const base::FilePath& owner_profile);
// Call only after authoritative settlement. The complete expected record is
// compared under the same interprocess lock as publication.
bool ClearPairedJoinJournal(const base::FilePath& profile,
                            std::string_view expected);
// Atomically preserves the exact completed attempt while removing the pending
// name. A retry after an uncertain final reply can recover that same attempt.
bool CompletePairedJoinJournal(const base::FilePath& profile,
                               std::string_view expected,
                               base::RepeatingCallback<bool(base::OnceCallback<bool()>)> fence = {});
// Only a new explicit join may retire an already confirmed prior completion.
bool DiscardCompletedPairedJoinJournal(const base::FilePath& profile,
                                       std::string_view expected);
// Test-only pause/retirement point on the blocking sequence before rename.
base::ScopedClosureRunner OverrideBeforeJoinCompletionForTesting(
    base::RepeatingClosure callback);

}  // namespace magican::welcome
#endif  // CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_JOIN_JOURNAL_H_
