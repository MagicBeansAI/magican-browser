// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_IMPORT_SAFARI_ZIP_IMPORT_CLIENT_H_
#define CHROME_BROWSER_MAGICAN_IMPORT_SAFARI_ZIP_IMPORT_CLIENT_H_

#include <stdint.h>

#include <memory>
#include <optional>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/scoped_observation.h"
#include "chrome/browser/magican/import/import_types.h"
#include "components/bookmarks/browser/base_bookmark_model_observer.h"
#include "components/bookmarks/browser/bookmark_model.h"
#include "components/reading_list/core/reading_list_model.h"
#include "components/reading_list/core/reading_list_model_observer.h"
#include "components/user_data_importer/utility/safari_data_import_client.h"

class Profile;

namespace user_data_importer {
class SafariDataImporter;
}

namespace password_manager {
class SavedPasswordsPresenter;
}

namespace magican::browser_import {

inline constexpr uint16_t kSafariZipItems =
    user_data_importer::FAVORITES | user_data_importer::HISTORY |
    user_data_importer::PASSWORDS | user_data_importer::READING_LIST;

// Desktop adapter for a user-selected Safari export. Lifecycle and conflict
// timeouts belong to the owning ImportRun.
class SafariZipImportClient final
    : public user_data_importer::SafariDataImportClient,
      public bookmarks::BaseBookmarkModelObserver,
      public ReadingListModelObserver {
 public:
  using ItemCallback =
      base::RepeatingCallback<void(user_data_importer::ImportItem,
                                   std::optional<size_t>,
                                   std::optional<ItemError>)>;

  SafariZipImportClient(
      Profile* profile,
      const base::FilePath& path,
      uint16_t items,
      ItemCallback item,
      ChromiumPasswordImportSession::SummaryCallback passwords);
  ~SafariZipImportClient() override;

  void Start();
  void ResolveConflicts(const std::vector<int>& ids);

 private:
  void OnTotalFailure() override;
  void OnBookmarksReady(user_data_importer::CountOrError result) override;
  void OnHistoryReady(user_data_importer::CountOrError result) override;
  void OnPasswordsReady(
      base::expected<password_manager::ImportResults,
                     user_data_importer::ImportPreparationError> results)
      override;
  void OnPaymentCardsReady(user_data_importer::CountOrError) override;
  void OnBookmarksImported(size_t count) override;
  void OnBookmarksAndReadingListImported(size_t bookmarks,
                                         size_t reading_list) override;
  void OnHistoryImported(size_t count) override;
  void OnHistoryImportFailed(size_t count) override;
  void OnPasswordsImported(
      const password_manager::ImportResults& results) override;
  void OnPaymentCardsImported(size_t) override;
  base::WeakPtr<user_data_importer::SafariDataImportClient> AsWeakPtr()
      override;

  void BookmarkModelChanged() override {}
  void BookmarkModelLoaded(bool ids_reassigned) override;
  void ReadingListModelLoaded(const ReadingListModel* model) override;
  void MaybePrepare();
  void OnPresenterReady();
  void Prepared();

  const base::FilePath path_;
  const uint16_t items_;
  const ItemCallback item_;
  const ChromiumPasswordImportSession::SummaryCallback passwords_;
  int remaining_preparations_;
  std::optional<ChromiumPasswordImportSession::Summary>
      pending_password_summary_;
  bool needs_choice_ = false;
  bool password_finished_in_preparation_ = false;
  bool presenter_ready_ = false;
  bool preparing_ = false;
  base::ScopedObservation<bookmarks::BookmarkModel,
                          bookmarks::BookmarkModelObserver>
      bookmark_observation_{this};
  base::ScopedObservation<ReadingListModel, ReadingListModelObserver>
      reading_list_observation_{this};
  std::unique_ptr<password_manager::SavedPasswordsPresenter> presenter_;
  std::unique_ptr<user_data_importer::SafariDataImporter> importer_;
  base::WeakPtrFactory<SafariZipImportClient> weak_factory_{this};
};

}  // namespace magican::browser_import

#endif  // CHROME_BROWSER_MAGICAN_IMPORT_SAFARI_ZIP_IMPORT_CLIENT_H_
