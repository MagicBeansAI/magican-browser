// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/import/safari_zip_import_client.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "chrome/browser/affiliations/affiliation_service_factory.h"
#include "chrome/browser/bookmarks/bookmark_model_factory.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/history/history_service_factory.h"
#include "chrome/browser/password_manager/factories/profile_password_store_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/reading_list/reading_list_model_factory.h"
#include "components/bookmarks/browser/bookmark_model.h"
#include "components/password_manager/core/browser/password_store/password_store_interface.h"
#include "components/password_manager/core/browser/ui/saved_passwords_presenter.h"
#include "components/reading_list/core/reading_list_model.h"
#include "components/user_data_importer/content/content_bookmark_parser.h"
#include "components/user_data_importer/utility/safari_data_importer.h"

namespace magican::browser_import {

using ChromiumSummary = ChromiumPasswordImportSession::Summary;
using Outcome = ChromiumPasswordImportSession::Outcome;
using password_manager::ImportResults;
using user_data_importer::ContentBookmarkParser;
using user_data_importer::CountOrError;
using user_data_importer::FAVORITES;
using user_data_importer::HISTORY;
using user_data_importer::ImportItem;
using user_data_importer::ImportPreparationError;
using user_data_importer::PASSWORDS;
using user_data_importer::READING_LIST;
using user_data_importer::SafariDataImportClient;
using user_data_importer::SafariDataImporter;
using user_data_importer::SafariImportOptions;

SafariZipImportClient::SafariZipImportClient(
    Profile* profile,
    const base::FilePath& path,
    uint16_t items,
    ItemCallback item,
    ChromiumPasswordImportSession::SummaryCallback passwords)
    : path_(path),
      items_(items),
      item_(std::move(item)),
      passwords_(std::move(passwords)),
      remaining_preparations_(!!(items & (FAVORITES | READING_LIST)) +
                              !!(items & HISTORY) + !!(items & PASSWORDS)) {
  auto* bookmarks = BookmarkModelFactory::GetForBrowserContext(profile);
  auto* reading_list = ReadingListModelFactory::GetForBrowserContext(profile);
  auto* history = HistoryServiceFactory::GetForProfile(
      profile, ServiceAccessType::EXPLICIT_ACCESS);
  auto store = ProfilePasswordStoreFactory::GetForProfile(
      profile, ServiceAccessType::EXPLICIT_ACCESS);
  if (!bookmarks || !reading_list || !history || !store) {
    return;
  }
  presenter_ = std::make_unique<password_manager::SavedPasswordsPresenter>(
      AffiliationServiceFactory::GetForProfile(profile), store, nullptr);
  importer_ = std::make_unique<SafariDataImporter>(
      this, presenter_.get(), nullptr, history, bookmarks, reading_list,
      nullptr, profile->GetPrefs(), std::make_unique<ContentBookmarkParser>(),
      g_browser_process->GetApplicationLocale(),
      SafariImportOptions{
          .bookmarks = !!(items & FAVORITES),
          .reading_list = !!(items & READING_LIST),
          .history = !!(items & HISTORY),
          .passwords = !!(items & PASSWORDS),
          .payment_cards = false,
          .profile_password_store = true,
          .report_preparation_errors = true,
          .max_uncompressed_entry_bytes = 64 * 1024 * 1024,
      });
  if ((items & FAVORITES) && !bookmarks->loaded()) {
    bookmark_observation_.Observe(bookmarks);
  }
  if ((items & READING_LIST) && !reading_list->loaded()) {
    reading_list_observation_.Observe(reading_list);
  }
}

SafariZipImportClient::~SafariZipImportClient() = default;

void SafariZipImportClient::Start() {
  if (!importer_) {
    OnTotalFailure();
    return;
  }
  if (items_ & PASSWORDS) {
    presenter_->Init(base::BindOnce(&SafariZipImportClient::OnPresenterReady,
                                    weak_factory_.GetWeakPtr()));
  } else {
    OnPresenterReady();
  }
}

void SafariZipImportClient::OnPresenterReady() {
  presenter_ready_ = true;
  MaybePrepare();
}

void SafariZipImportClient::BookmarkModelLoaded(bool ids_reassigned) {
  bookmark_observation_.Reset();
  MaybePrepare();
}

void SafariZipImportClient::ReadingListModelLoaded(
    const ReadingListModel* model) {
  reading_list_observation_.Reset();
  MaybePrepare();
}

void SafariZipImportClient::MaybePrepare() {
  if (presenter_ready_ && !preparing_ && !bookmark_observation_.IsObserving() &&
      !reading_list_observation_.IsObserving()) {
    preparing_ = true;
    importer_->PrepareImport(path_);
  }
}

void SafariZipImportClient::OnTotalFailure() {
  for (ImportItem item : SupportedItems()) {
    if (items_ & item) {
      item_.Run(item, std::nullopt, ItemError::kSourceUnreadable);
    }
  }
}

void SafariZipImportClient::OnBookmarksReady(CountOrError result) {
  if (!result.has_value()) {
    for (ImportItem item : {FAVORITES, READING_LIST}) {
      if (items_ & item) {
        item_.Run(item, std::nullopt, ItemError::kWriteFailed);
      }
    }
  }
  Prepared();
}

void SafariZipImportClient::OnHistoryReady(CountOrError result) {
  if (!result.has_value()) {
    item_.Run(HISTORY, std::nullopt, ItemError::kWriteFailed);
  }
  Prepared();
}

void SafariZipImportClient::OnPasswordsReady(
    base::expected<ImportResults, ImportPreparationError> results) {
  ChromiumSummary summary;
  if (!results.has_value()) {
    summary.outcome = Outcome::kImportFailed;
    password_finished_in_preparation_ = true;
    passwords_.Run(summary);
  } else if (results->status == ImportResults::CONFLICTS) {
    for (const password_manager::ImportEntry& entry :
         results->displayed_entries) {
      // The shared importer labels conflict candidates VALID. The enclosing
      // CONFLICTS status is what makes these entries selectable.
      summary.conflicts.push_back({entry.id, entry.url, entry.username});
    }
    if (!summary.conflicts.empty()) {
      summary.outcome = Outcome::kConflicts;
      summary.rows_read = results->number_to_import + summary.conflicts.size();
      needs_choice_ = true;
      // Report conflicts only after CompleteImport has scheduled its work.
      // A password-only run can otherwise advance before preparation ends.
      pending_password_summary_ = std::move(summary);
    }
  } else if (results->status != ImportResults::SUCCESS) {
    password_finished_in_preparation_ = true;
    summary.outcome = results->status == ImportResults::NONE
                          ? Outcome::kNothingToImport
                          : Outcome::kImportFailed;
    passwords_.Run(summary);
  }
  Prepared();
}

void SafariZipImportClient::Prepared() {
  if (--remaining_preparations_ != 0) {
    return;
  }
  importer_->CompleteImport({},
                            needs_choice_ || password_finished_in_preparation_);
  if (pending_password_summary_) {
    passwords_.Run(*pending_password_summary_);
    pending_password_summary_.reset();
  }
}

void SafariZipImportClient::ResolveConflicts(const std::vector<int>& ids) {
  importer_->CompletePasswords(ids, base::DoNothing());
}

void SafariZipImportClient::OnBookmarksImported(size_t count) {
  OnBookmarksAndReadingListImported(count, 0);
}

void SafariZipImportClient::OnBookmarksAndReadingListImported(
    size_t bookmarks,
    size_t reading_list) {
  if (items_ & FAVORITES) {
    item_.Run(FAVORITES, bookmarks, std::nullopt);
  }
  if (items_ & READING_LIST) {
    item_.Run(READING_LIST, reading_list, std::nullopt);
  }
}

void SafariZipImportClient::OnHistoryImported(size_t count) {
  item_.Run(HISTORY, count, std::nullopt);
}

void SafariZipImportClient::OnHistoryImportFailed(size_t count) {
  item_.Run(HISTORY, count, ItemError::kSourceMalformed);
}

void SafariZipImportClient::OnPasswordsImported(const ImportResults& results) {
  ChromiumSummary summary;
  summary.outcome = results.status == ImportResults::SUCCESS
                        ? Outcome::kImported
                        : Outcome::kImportFailed;
  summary.imported = results.number_imported;
  summary.invalid_rows = results.displayed_entries.size();
  summary.rows_read = summary.imported + summary.invalid_rows;
  passwords_.Run(summary);
}

void SafariZipImportClient::OnPaymentCardsReady(CountOrError) {}
void SafariZipImportClient::OnPaymentCardsImported(size_t) {}

base::WeakPtr<SafariDataImportClient> SafariZipImportClient::AsWeakPtr() {
  return weak_factory_.GetWeakPtr();
}

}  // namespace magican::browser_import
