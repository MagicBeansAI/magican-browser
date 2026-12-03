// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_import_ledger.h"

#include <algorithm>
#include <utility>

#include "base/json/values_util.h"
#include "base/numerics/safe_conversions.h"
#include "base/values.h"
#include "components/pref_registry/pref_registry_syncable.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "components/user_data_importer/common/importer_data_types.h"

namespace importer {

namespace {

constexpr char kLastImport[] = "last_import";
constexpr char kBookmarksWatermark[] = "bookmarks_watermark";
constexpr char kHistoryWatermark[] = "history_watermark";
constexpr char kCounts[] = "counts";
constexpr char kBookmarksCount[] = "bookmarks";
constexpr char kHistoryCount[] = "history";
constexpr char kSearchEnginesCount[] = "search_engines";
constexpr char kAutofillCount[] = "autofill";

base::Time ReadTime(const base::DictValue& dict, const char* key) {
  return base::ValueToTime(dict.Find(key)).value_or(base::Time());
}

void AdvanceWatermark(base::DictValue& dict,
                      const char* key,
                      base::Time newest) {
  if (newest.is_null()) {
    return;
  }
  const base::Time current = ReadTime(dict, key);
  if (newest > current) {
    dict.Set(key, base::TimeToValue(newest));
  }
}

}  // namespace

void RegisterChromiumImportLedgerPrefs(
    user_prefs::PrefRegistrySyncable* registry) {
  // Local to this device: it describes files on this Mac.
  registry->RegisterDictionaryPref(kChromiumImportLedgerPref);
  registry->RegisterBooleanPref(kBrowserImportCompletedPref, false);
}

std::optional<ChromiumImportLedgerEntry> ReadChromiumImportLedgerEntry(
    const PrefService& prefs,
    const std::string& source_key) {
  const base::DictValue* dict =
      prefs.GetDict(kChromiumImportLedgerPref).FindDict(source_key);
  if (!dict) {
    return std::nullopt;
  }
  ChromiumImportLedgerEntry entry;
  entry.last_import = ReadTime(*dict, kLastImport);
  entry.bookmarks_watermark = ReadTime(*dict, kBookmarksWatermark);
  entry.history_watermark = ReadTime(*dict, kHistoryWatermark);
  if (const base::DictValue* counts = dict->FindDict(kCounts)) {
    entry.bookmarks_count = counts->FindInt(kBookmarksCount).value_or(0);
    entry.history_count = counts->FindInt(kHistoryCount).value_or(0);
    entry.search_engines_count =
        counts->FindInt(kSearchEnginesCount).value_or(0);
    entry.autofill_count = counts->FindInt(kAutofillCount).value_or(0);
  }
  return entry;
}

void RecordChromiumImportRun(PrefService& prefs,
                             const std::string& source_key,
                             const ChromiumImportRunSummary& run,
                             base::Time now) {
  if (source_key.empty()) {
    return;
  }
  ScopedDictPrefUpdate update(&prefs, kChromiumImportLedgerPref);
  base::DictValue* entry = update->EnsureDict(source_key);
  entry->Set(kLastImport, base::TimeToValue(now));

  if (run.clean_items & user_data_importer::FAVORITES) {
    AdvanceWatermark(*entry, kBookmarksWatermark, run.newest_bookmark);
  }
  if (run.clean_items & user_data_importer::HISTORY) {
    AdvanceWatermark(*entry, kHistoryWatermark, run.newest_history_visit);
  }

  // Taken after the watermark writes above, which add keys to `entry`.
  base::DictValue* counts = entry->EnsureDict(kCounts);
  if (run.clean_items & user_data_importer::FAVORITES) {
    counts->Set(kBookmarksCount,
                base::saturated_cast<int>(run.bookmarks_count));
  }
  if (run.clean_items & user_data_importer::HISTORY) {
    counts->Set(kHistoryCount, base::saturated_cast<int>(run.history_count));
  }
  if (run.clean_items & user_data_importer::SEARCH_ENGINES) {
    counts->Set(kSearchEnginesCount,
                base::saturated_cast<int>(run.search_engines_count));
  }
  if (run.clean_items & user_data_importer::AUTOFILL_FORM_DATA) {
    counts->Set(kAutofillCount, base::saturated_cast<int>(run.autofill_count));
  }
}

}  // namespace importer
