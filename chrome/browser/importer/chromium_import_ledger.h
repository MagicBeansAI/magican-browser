// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_IMPORTER_CHROMIUM_IMPORT_LEDGER_H_
#define CHROME_BROWSER_IMPORTER_CHROMIUM_IMPORT_LEDGER_H_

#include <stddef.h>
#include <stdint.h>

#include <optional>
#include <string>

#include "base/time/time.h"

class PrefService;

namespace user_prefs {
class PrefRegistrySyncable;
}  // namespace user_prefs

// The import ledger: one entry per Chromium-family source profile imported
// into this (target) profile, kept in the target's prefs. It lets "import
// again" read only what is new, and lets the import page say "Last imported
// 3 Dec".
//
// It holds the source key ("<browser>/<profile dir>"), times and counts. It
// never holds a URL, a title, a user name or any other browsing data.
namespace importer {

// Dictionary pref: source key -> entry.
inline constexpr char kChromiumImportLedgerPref[] = "magican.import.ledger";
// Local to a profile. Used to retire the first-run import suggestion.
inline constexpr char kBrowserImportCompletedPref[] =
    "magican.import.completed";

void RegisterChromiumImportLedgerPrefs(
    user_prefs::PrefRegistrySyncable* registry);

struct ChromiumImportLedgerEntry {
  // When the last import from this source finished.
  base::Time last_import;
  // The newest bookmark `date_added` and history `last_visit_time` imported
  // so far. Re-imports read only newer entries.
  base::Time bookmarks_watermark;
  base::Time history_watermark;
  // Items received from the source in the last import that read them; for
  // history, the visits the backend actually stored.
  int bookmarks_count = 0;
  int history_count = 0;
  int search_engines_count = 0;
  int autofill_count = 0;
};

// What one finished import saw, to fold into the ledger.
struct ChromiumImportRunSummary {
  // ImportItem bits that ended without any failure. Only these advance their
  // watermark and replace their count: after a partial failure, the next
  // import reads the item again from the previous watermark.
  uint16_t clean_items = 0;
  // Null when the run sent no bookmark or history row.
  base::Time newest_bookmark;
  base::Time newest_history_visit;
  size_t bookmarks_count = 0;
  size_t history_count = 0;
  size_t search_engines_count = 0;
  size_t autofill_count = 0;
};

std::optional<ChromiumImportLedgerEntry> ReadChromiumImportLedgerEntry(
    const PrefService& prefs,
    const std::string& source_key);

// Folds `run` into the entry for `source_key`, stamping it with `now`.
// Watermarks never move backwards.
void RecordChromiumImportRun(PrefService& prefs,
                             const std::string& source_key,
                             const ChromiumImportRunSummary& run,
                             base::Time now);

}  // namespace importer

#endif  // CHROME_BROWSER_IMPORTER_CHROMIUM_IMPORT_LEDGER_H_
