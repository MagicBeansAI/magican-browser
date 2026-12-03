// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/import/import_types.h"

namespace magican::browser_import {

namespace {

using user_data_importer::ImportItem;
using Outcome = ChromiumPasswordImportSession::Outcome;

struct ItemNameRow {
  ImportItem item;
  std::string_view name;
};

// Display order (A.2).
constexpr ItemNameRow kItemNames[] = {
    {user_data_importer::FAVORITES, "bookmarks"},
    {user_data_importer::HISTORY, "history"},
    {user_data_importer::PASSWORDS, "passwords"},
    {user_data_importer::SEARCH_ENGINES, "search_engines"},
    {user_data_importer::AUTOFILL_FORM_DATA, "autofill"},
    {user_data_importer::HOME_PAGE, "home_page"},
    {user_data_importer::READING_LIST, "reading_list"},
};

constexpr ImportItem kSupportedItems[] = {
    user_data_importer::FAVORITES,          user_data_importer::HISTORY,
    user_data_importer::PASSWORDS,          user_data_importer::SEARCH_ENGINES,
    user_data_importer::AUTOFILL_FORM_DATA, user_data_importer::HOME_PAGE,
    user_data_importer::READING_LIST,
};

// JSON numbers carry counts; base::Value has no unsigned 64-bit integer.
base::Value CountToValue(const std::optional<size_t>& count) {
  return count ? base::Value(static_cast<double>(*count)) : base::Value();
}

}  // namespace

std::string_view ErrorCodeName(ErrorCode code) {
  switch (code) {
    case ErrorCode::kNotAvailable:
      return "not_available";
    case ErrorCode::kBadArguments:
      return "bad_arguments";
    case ErrorCode::kNeedsUserActivation:
      return "needs_user_activation";
    case ErrorCode::kBusy:
      return "busy";
    case ErrorCode::kUnknownSource:
      return "unknown_source";
    case ErrorCode::kPlanStale:
      return "plan_stale";
    case ErrorCode::kUnknownImport:
      return "unknown_import";
    case ErrorCode::kFileUnreadable:
      return "file_unreadable";
    case ErrorCode::kInternal:
      return "internal";
  }
  return "internal";
}

std::string_view RowStateName(RowState state) {
  switch (state) {
    case RowState::kPending:
      return "pending";
    case RowState::kActive:
      return "active";
    case RowState::kCheckingKeychain:
      return "checking_keychain";
    case RowState::kNeedsChoice:
      return "needs_choice";
    case RowState::kDone:
      return "done";
    case RowState::kSkipped:
      return "skipped";
    case RowState::kFailed:
      return "failed";
    case RowState::kCancelled:
      return "cancelled";
  }
  return "failed";
}

std::string_view ItemErrorName(ItemError error) {
  switch (error) {
    case ItemError::kSourceUnreadable:
      return "source_unreadable";
    case ItemError::kSourceTooLarge:
      return "source_too_large";
    case ItemError::kSourceMalformed:
      return "source_malformed";
    case ItemError::kUserSkipped:
      return "user_skipped";
    case ItemError::kKeychainDenied:
      return "keychain_denied";
    case ItemError::kKeychainNoKey:
      return "keychain_no_key";
    case ItemError::kKeychainLocked:
      return "keychain_locked";
    case ItemError::kKeychainError:
      return "keychain_error";
    case ItemError::kWrongKey:
      return "wrong_key";
    case ItemError::kWriteFailed:
      return "write_failed";
    case ItemError::kProfileCreateFailed:
      return "profile_create_failed";
    case ItemError::kInternal:
      return "internal";
  }
  return "internal";
}

std::string_view TargetKindName(TargetKind kind) {
  switch (kind) {
    case TargetKind::kCurrent:
      return "current";
    case TargetKind::kExisting:
      return "existing";
    case TargetKind::kNew:
      return "new";
    case TargetKind::kSkip:
      return "skip";
  }
  return "skip";
}

std::optional<TargetKind> TargetKindFromName(std::string_view name) {
  for (TargetKind kind : {TargetKind::kCurrent, TargetKind::kExisting,
                          TargetKind::kNew, TargetKind::kSkip}) {
    if (name == TargetKindName(kind)) {
      return kind;
    }
  }
  return std::nullopt;
}

std::optional<PasswordChoice> PasswordChoiceFromName(std::string_view name) {
  if (name == "consented") {
    return PasswordChoice::kConsented;
  }
  if (name == "skipped") {
    return PasswordChoice::kSkipped;
  }
  if (name == "none") {
    return PasswordChoice::kNone;
  }
  return std::nullopt;
}

base::DictValue MakeRejection(ErrorCode code) {
  return base::DictValue().Set("code", ErrorCodeName(code));
}

base::span<const ImportItem> SupportedItems() {
  return kSupportedItems;
}

std::string_view ItemName(ImportItem item) {
  for (const ItemNameRow& row : kItemNames) {
    if (row.item == item) {
      return row.name;
    }
  }
  return {};
}

std::optional<ImportItem> ItemFromName(std::string_view name) {
  for (const ItemNameRow& row : kItemNames) {
    if (row.name == name) {
      return row.item;
    }
  }
  return std::nullopt;
}

base::ListValue ItemsToList(uint16_t items) {
  base::ListValue list;
  for (ImportItem item : kSupportedItems) {
    if (items & item) {
      list.Append(ItemName(item));
    }
  }
  return list;
}

base::Value TimeToValue(base::Time time) {
  if (time.is_null()) {
    return base::Value();
  }
  return base::Value(static_cast<double>(time.InMillisecondsSinceUnixEpoch()));
}

ItemError ItemErrorFromImporter(importer::ImportItemError error) {
  switch (error) {
    case importer::ImportItemError::kSourceUnreadable:
      return ItemError::kSourceUnreadable;
    case importer::ImportItemError::kSourceTooLarge:
      return ItemError::kSourceTooLarge;
    case importer::ImportItemError::kSourceMalformed:
      return ItemError::kSourceMalformed;
  }
  return ItemError::kSourceUnreadable;
}

ItemCounts::ItemCounts() = default;
ItemCounts::ItemCounts(const ItemCounts&) = default;
ItemCounts& ItemCounts::operator=(const ItemCounts&) = default;
ItemCounts::~ItemCounts() = default;

bool ProgressRow::IsTerminal() const {
  return state == RowState::kDone || state == RowState::kSkipped ||
         state == RowState::kFailed || state == RowState::kCancelled;
}

base::DictValue ProgressRow::ToValue() const {
  base::DictValue value;
  value.Set("run_id", run_id);
  value.Set("item", ItemName(item));
  value.Set("state", RowStateName(state));
  if (counts) {
    value.Set("counts",
              base::DictValue()
                  .Set("read", CountToValue(counts->read))
                  .Set("imported", CountToValue(counts->imported))
                  .Set("already_there", CountToValue(counts->already_there))
                  .Set("skipped", CountToValue(counts->skipped))
                  .Set("failed", CountToValue(counts->failed))
                  .Set("imported_includes_existing",
                       counts->imported_includes_existing));
  } else {
    value.Set("counts", base::Value());
  }
  if (error) {
    value.Set("error", ItemErrorName(*error));
  } else {
    value.Set("error", base::Value());
  }
  value.Set("offer_csv", offer_csv);
  return value;
}

void ApplyPasswordSummary(const ChromiumPasswordImportSession::Summary& summary,
                          ProgressRow& row) {
  row.counts.reset();
  row.error.reset();
  row.offer_csv = summary.offer_csv_fallback;
  // Every outcome but a cancel reports what the source sent (A.5).
  if (summary.outcome != Outcome::kCancelled) {
    row.counts.emplace();
    row.counts->read = summary.rows_read;
  }
  switch (summary.outcome) {
    case Outcome::kImported:
    case Outcome::kNothingToImport:
      row.state = RowState::kDone;
      row.counts->imported = summary.imported;
      row.counts->imported_includes_existing = true;
      row.counts->skipped =
          summary.blocklisted_skipped + summary.blocked_in_target +
          summary.unsupported_skipped + summary.duplicates_in_source;
      row.counts->failed = summary.undecryptable + summary.invalid_rows;
      return;
    case Outcome::kConflicts:
      row.state = RowState::kNeedsChoice;
      return;
    case Outcome::kSourceUnreadable:
      row.state = RowState::kFailed;
      row.error = ItemError::kSourceUnreadable;
      return;
    case Outcome::kSkippedKeychainDenied:
      row.state = RowState::kSkipped;
      row.error = ItemError::kKeychainDenied;
      return;
    case Outcome::kSkippedNoKey:
      row.state = RowState::kSkipped;
      row.error = ItemError::kKeychainNoKey;
      return;
    case Outcome::kSkippedKeychainLocked:
      row.state = RowState::kSkipped;
      row.error = ItemError::kKeychainLocked;
      return;
    case Outcome::kSkippedKeychainError:
      row.state = RowState::kSkipped;
      row.error = ItemError::kKeychainError;
      return;
    case Outcome::kSkippedWrongKey:
      row.state = RowState::kSkipped;
      row.error = ItemError::kWrongKey;
      return;
    case Outcome::kImportFailed:
      row.state = RowState::kFailed;
      row.error = ItemError::kWriteFailed;
      return;
    case Outcome::kCancelled:
      row.state = RowState::kCancelled;
      row.offer_csv = false;
      return;
  }
}

}  // namespace magican::browser_import
