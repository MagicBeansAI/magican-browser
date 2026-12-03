// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_TYPES_H_
#define CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_TYPES_H_

#include <stddef.h>
#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/containers/span.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/importer/chromium_password_import_session.h"
#include "chrome/common/importer/importer_bridge.h"
#include "components/user_data_importer/common/importer_data_types.h"

// The wire vocabulary of the magican://import page (design appendix A.2,
// A.3, A.5): enum names, rows and the password outcome mapping. Everything
// here is data the page may see: counts, codes, profile and browser names.
// Never a password, a path, a URL from browsing data or raw error text.
namespace magican::browser_import {

// ImportErrorCode: the only content of a rejection ({code}).
enum class ErrorCode {
  kNotAvailable,
  kBadArguments,
  kNeedsUserActivation,
  kBusy,
  kUnknownSource,
  kPlanStale,
  kUnknownImport,
  kFileUnreadable,
  kInternal,
};

enum class RowState {
  kPending,
  kActive,
  // The password row's Safe Storage key is being read. macOS decides whether
  // that shows a prompt, and the run may already hold the key.
  kCheckingKeychain,
  kNeedsChoice,
  kDone,
  kSkipped,
  kFailed,
  kCancelled,
};

enum class ItemError {
  // The source file could not be copied or read, or its copy failed
  // SQLite's quick_check. Usually the source browser is running: the page
  // says "Quit X and import again".
  kSourceUnreadable,
  kSourceTooLarge,
  kSourceMalformed,
  kUserSkipped,
  kKeychainDenied,
  kKeychainNoKey,
  kKeychainLocked,
  kKeychainError,
  // The key read from the keychain does not decrypt this profile's
  // passwords. Nothing was written.
  kWrongKey,
  kWriteFailed,
  kProfileCreateFailed,
  kInternal,
};

enum class TargetKind { kCurrent, kExisting, kNew, kSkip };

enum class PasswordChoice { kConsented, kSkipped, kNone };

std::string_view ErrorCodeName(ErrorCode code);
std::string_view RowStateName(RowState state);
std::string_view ItemErrorName(ItemError error);
std::string_view TargetKindName(TargetKind kind);
std::optional<TargetKind> TargetKindFromName(std::string_view name);
std::optional<PasswordChoice> PasswordChoiceFromName(std::string_view name);

// The rejection value: {code}. No message: the page has its own words for
// each code, and no native text can reach it.
base::DictValue MakeRejection(ErrorCode code);

// The ImportItem bits the page knows for Chromium-family sources, in display
// order (A.2): bookmarks, history, passwords, search_engines, autofill,
// home_page.
base::span<const user_data_importer::ImportItem> SupportedItems();
// The page's name for one of SupportedItems(); "" for any other bit.
std::string_view ItemName(user_data_importer::ImportItem item);
// The bit for a page item name; nullopt for unknown names and for page items
// with no Chromium-family import yet (reading_list, extensions, ...).
std::optional<user_data_importer::ImportItem> ItemFromName(
    std::string_view name);
// `items` (an ImportItem mask) as page names, in display order.
base::ListValue ItemsToList(uint16_t items);

// Milliseconds since the Unix epoch as a JSON number, or null.
base::Value TimeToValue(base::Time time);

ItemError ItemErrorFromImporter(importer::ImportItemError error);

// ItemCounts (A.3, A.5): only what the core reports; every other count is
// null. Today only password rows carry counts: the import process reports
// start, end and failure per item, not per-item written or deduplicated
// counts.
struct ItemCounts {
  ItemCounts();
  ItemCounts(const ItemCounts&);
  ItemCounts& operator=(const ItemCounts&);
  ~ItemCounts();

  // Rows the source sent.
  std::optional<size_t> read;
  // Written. For passwords this is PasswordImporter's number_imported, which
  // also counts passwords identical to one already saved
  // (`imported_includes_existing`).
  std::optional<size_t> imported;
  std::optional<size_t> already_there;
  // Deliberately not imported: "never save" rows, sites the target profile
  // never saves, non-website logins, older duplicates of the same login in
  // the source.
  std::optional<size_t> skipped;
  // Could not be imported: undecryptable rows (a stray row from another
  // key) and rows PasswordImporter rejected.
  std::optional<size_t> failed;
  bool imported_includes_existing = false;
};

struct ProgressRow {
  std::string run_id;
  user_data_importer::ImportItem item = user_data_importer::NONE;
  RowState state = RowState::kPending;
  // Password rows once terminal or waiting for a choice; null otherwise.
  std::optional<ItemCounts> counts;
  std::optional<ItemError> error;
  bool offer_csv = false;

  bool IsTerminal() const;
  base::DictValue ToValue() const;
};

// Updates a password row from a session summary (A.5 mapping), with its
// counts. kCancelled becomes `cancelled`; the caller turns it into
// `failed` / `internal` when the cancel was not the user's.
void ApplyPasswordSummary(const ChromiumPasswordImportSession::Summary& summary,
                          ProgressRow& row);

}  // namespace magican::browser_import

#endif  // CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_TYPES_H_
