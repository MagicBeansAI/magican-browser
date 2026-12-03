// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_import_ledger.h"

#include <optional>
#include <string>

#include "base/json/json_writer.h"
#include "base/time/time.h"
#include "components/sync_preferences/testing_pref_service_syncable.h"
#include "components/user_data_importer/common/importer_data_types.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace importer {
namespace {

constexpr char kKey[] = "chrome/Profile 1";

class ChromiumImportLedgerTest : public testing::Test {
 protected:
  void SetUp() override {
    RegisterChromiumImportLedgerPrefs(prefs_.registry());
  }

  sync_preferences::TestingPrefServiceSyncable prefs_;
  const base::Time t0_ = base::Time::FromSecondsSinceUnixEpoch(1'700'000'000);
};

TEST_F(ChromiumImportLedgerTest, EmptyByDefault) {
  EXPECT_FALSE(ReadChromiumImportLedgerEntry(prefs_, kKey));
}

TEST_F(ChromiumImportLedgerTest, RecordsCleanItems) {
  ChromiumImportRunSummary run;
  run.clean_items = user_data_importer::FAVORITES |
                    user_data_importer::HISTORY |
                    user_data_importer::SEARCH_ENGINES;
  run.newest_bookmark = t0_;
  run.newest_history_visit = t0_ + base::Hours(1);
  run.bookmarks_count = 12;
  run.history_count = 340;
  run.search_engines_count = 2;
  run.autofill_count = 9;  // AUTOFILL_FORM_DATA was not clean: ignored.
  RecordChromiumImportRun(prefs_, kKey, run, t0_ + base::Days(1));

  std::optional<ChromiumImportLedgerEntry> entry =
      ReadChromiumImportLedgerEntry(prefs_, kKey);
  ASSERT_TRUE(entry);
  EXPECT_EQ(t0_ + base::Days(1), entry->last_import);
  EXPECT_EQ(t0_, entry->bookmarks_watermark);
  EXPECT_EQ(t0_ + base::Hours(1), entry->history_watermark);
  EXPECT_EQ(12, entry->bookmarks_count);
  EXPECT_EQ(340, entry->history_count);
  EXPECT_EQ(2, entry->search_engines_count);
  EXPECT_EQ(0, entry->autofill_count);
  EXPECT_FALSE(ReadChromiumImportLedgerEntry(prefs_, "chrome/Default"));
}

TEST_F(ChromiumImportLedgerTest, WatermarksNeverMoveBackOrAdvanceOnFailure) {
  ChromiumImportRunSummary first;
  first.clean_items =
      user_data_importer::FAVORITES | user_data_importer::HISTORY;
  first.newest_bookmark = t0_;
  first.newest_history_visit = t0_;
  RecordChromiumImportRun(prefs_, kKey, first, t0_);

  // Older rows (nothing new) and an empty run keep the watermarks.
  ChromiumImportRunSummary older;
  older.clean_items =
      user_data_importer::FAVORITES | user_data_importer::HISTORY;
  older.newest_bookmark = t0_ - base::Days(3);
  RecordChromiumImportRun(prefs_, kKey, older, t0_ + base::Days(1));

  // History failed in part: its watermark must not advance.
  ChromiumImportRunSummary partial;
  partial.clean_items = user_data_importer::FAVORITES;
  partial.newest_bookmark = t0_ + base::Days(2);
  partial.newest_history_visit = t0_ + base::Days(2);
  RecordChromiumImportRun(prefs_, kKey, partial, t0_ + base::Days(2));

  std::optional<ChromiumImportLedgerEntry> entry =
      ReadChromiumImportLedgerEntry(prefs_, kKey);
  ASSERT_TRUE(entry);
  EXPECT_EQ(t0_ + base::Days(2), entry->bookmarks_watermark);
  EXPECT_EQ(t0_, entry->history_watermark);
  EXPECT_EQ(t0_ + base::Days(2), entry->last_import);
}

TEST_F(ChromiumImportLedgerTest, HoldsNoBrowsingData) {
  ChromiumImportRunSummary run;
  run.clean_items = user_data_importer::FAVORITES | user_data_importer::HISTORY;
  run.newest_bookmark = t0_;
  run.newest_history_visit = t0_;
  run.bookmarks_count = 1;
  run.history_count = 1;
  RecordChromiumImportRun(prefs_, kKey, run, t0_);

  std::optional<std::string> json =
      base::WriteJson(prefs_.GetDict(kChromiumImportLedgerPref));
  ASSERT_TRUE(json);
  EXPECT_EQ(std::string::npos, json->find("http"));
  EXPECT_EQ(std::string::npos, json->find("://"));
  EXPECT_NE(std::string::npos, json->find(kKey));
}

}  // namespace
}  // namespace importer
