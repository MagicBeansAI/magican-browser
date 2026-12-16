// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_JOIN_JOURNAL_H_
#define CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_JOIN_JOURNAL_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"

namespace magican::welcome {

// Blocking operations on the owning profile's local-only join journal. A
// damaged or unreadable journal is an error, never an absent attempt.
enum class PairedJournalState { kAbsent, kPresent, kError };
struct PairedJournalRead {
  PairedJournalState state = PairedJournalState::kError;
  std::string record;
};
PairedJournalRead ReadPairedJoinJournal(const base::FilePath& profile);
// Publishes exactly once and synchronizes the file and directory. Existing
// (even malformed) state is never overwritten.
bool CreatePairedJoinJournal(const base::FilePath& profile,
                             std::string_view record);
// Call only after authoritative settlement. The complete expected record is
// compared under the same interprocess lock as publication.
bool ClearPairedJoinJournal(const base::FilePath& profile,
                            std::string_view expected);

}  // namespace magican::welcome
#endif  // CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_JOIN_JOURNAL_H_
