// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/import/import_types.h"

#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::browser_import {
namespace {

using Outcome = ChromiumPasswordImportSession::Outcome;
using Summary = ChromiumPasswordImportSession::Summary;

ProgressRow PasswordRow() {
  return {.run_id = "r1", .item = user_data_importer::PASSWORDS};
}

TEST(MagicanImportTypesTest, ItemNamesRoundTripInDisplayOrder) {
  base::ListValue all = ItemsToList(user_data_importer::ALL);
  ASSERT_EQ(all.size(), 6u);
  EXPECT_EQ(all[0].GetString(), "bookmarks");
  EXPECT_EQ(all[1].GetString(), "history");
  EXPECT_EQ(all[2].GetString(), "passwords");
  EXPECT_EQ(all[3].GetString(), "search_engines");
  EXPECT_EQ(all[4].GetString(), "autofill");
  EXPECT_EQ(all[5].GetString(), "home_page");
  for (user_data_importer::ImportItem item : SupportedItems()) {
    EXPECT_EQ(ItemFromName(ItemName(item)), item);
  }
  // Page items with no Chromium-family import yet, and cookies.
  EXPECT_EQ(ItemFromName("reading_list"), user_data_importer::READING_LIST);
  EXPECT_FALSE(ItemFromName("cookies"));
  EXPECT_EQ(ItemName(user_data_importer::COOKIES), "");
}

TEST(MagicanImportTypesTest, RejectionIsACodeOnly) {
  base::DictValue rejection = MakeRejection(ErrorCode::kPlanStale);
  EXPECT_EQ(rejection.size(), 1u);
  ASSERT_TRUE(rejection.FindString("code"));
  EXPECT_EQ(*rejection.FindString("code"), "plan_stale");
}

TEST(MagicanImportTypesTest, ImportedRowCarriesOnlyCoreCounts) {
  Summary summary;
  summary.outcome = Outcome::kImported;
  summary.rows_read = 12;
  summary.imported = 5;
  summary.blocklisted_skipped = 1;
  summary.blocked_in_target = 1;
  summary.unsupported_skipped = 1;
  summary.duplicates_in_source = 1;
  summary.undecryptable = 1;
  summary.invalid_rows = 2;
  ProgressRow row = PasswordRow();
  ApplyPasswordSummary(summary, row);
  EXPECT_EQ(row.state, RowState::kDone);
  ASSERT_TRUE(row.counts);
  EXPECT_EQ(row.counts->read, 12u);
  EXPECT_EQ(row.counts->imported, 5u);
  EXPECT_EQ(row.counts->skipped, 4u);
  EXPECT_EQ(row.counts->failed, 3u);
  EXPECT_FALSE(row.counts->already_there);
  EXPECT_TRUE(row.counts->imported_includes_existing);
  EXPECT_FALSE(row.error);

  base::DictValue value = row.ToValue();
  const base::DictValue* counts = value.FindDict("counts");
  ASSERT_TRUE(counts);
  // Not reported by the core: null, never a guessed zero.
  ASSERT_TRUE(counts->Find("already_there"));
  EXPECT_TRUE(counts->Find("already_there")->is_none());
  EXPECT_EQ(counts->FindDouble("imported"), 5.0);
  EXPECT_EQ(counts->FindBool("imported_includes_existing"), true);
}

TEST(MagicanImportTypesTest, KeychainOutcomesSkipAndOfferCsv) {
  struct Case {
    Outcome outcome;
    ItemError error;
  } cases[] = {
      {Outcome::kSkippedKeychainDenied, ItemError::kKeychainDenied},
      {Outcome::kSkippedNoKey, ItemError::kKeychainNoKey},
      {Outcome::kSkippedKeychainLocked, ItemError::kKeychainLocked},
      {Outcome::kSkippedKeychainError, ItemError::kKeychainError},
      {Outcome::kSkippedWrongKey, ItemError::kWrongKey},
  };
  for (const Case& test_case : cases) {
    Summary summary;
    summary.outcome = test_case.outcome;
    summary.offer_csv_fallback = true;
    ProgressRow row = PasswordRow();
    ApplyPasswordSummary(summary, row);
    EXPECT_EQ(row.state, RowState::kSkipped);
    EXPECT_EQ(row.error, test_case.error);
    EXPECT_TRUE(row.offer_csv);
    // What the source sent, nothing else.
    ASSERT_TRUE(row.counts);
    EXPECT_EQ(row.counts->read, 0u);
    EXPECT_FALSE(row.counts->imported);
  }
}

TEST(MagicanImportTypesTest, OtherPasswordOutcomes) {
  Summary summary;
  ProgressRow row = PasswordRow();

  summary.outcome = Outcome::kConflicts;
  ApplyPasswordSummary(summary, row);
  EXPECT_EQ(row.state, RowState::kNeedsChoice);
  EXPECT_FALSE(row.IsTerminal());

  summary.outcome = Outcome::kSourceUnreadable;
  ApplyPasswordSummary(summary, row);
  EXPECT_EQ(row.state, RowState::kFailed);
  EXPECT_EQ(row.error, ItemError::kSourceUnreadable);

  summary.outcome = Outcome::kImportFailed;
  ApplyPasswordSummary(summary, row);
  EXPECT_EQ(row.error, ItemError::kWriteFailed);

  summary.outcome = Outcome::kCancelled;
  summary.offer_csv_fallback = true;
  ApplyPasswordSummary(summary, row);
  EXPECT_EQ(row.state, RowState::kCancelled);
  EXPECT_FALSE(row.offer_csv);
  EXPECT_FALSE(row.counts);
  EXPECT_TRUE(row.IsTerminal());
}

TEST(MagicanImportTypesTest, ImporterErrorsKeepTheirCause) {
  EXPECT_EQ(ItemErrorFromImporter(importer::ImportItemError::kSourceUnreadable),
            ItemError::kSourceUnreadable);
  EXPECT_EQ(ItemErrorFromImporter(importer::ImportItemError::kSourceTooLarge),
            ItemError::kSourceTooLarge);
  EXPECT_EQ(ItemErrorFromImporter(importer::ImportItemError::kSourceMalformed),
            ItemError::kSourceMalformed);
}

}  // namespace
}  // namespace magican::browser_import
