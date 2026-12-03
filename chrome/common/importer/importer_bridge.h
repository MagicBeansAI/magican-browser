// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_COMMON_IMPORTER_IMPORTER_BRIDGE_H_
#define CHROME_COMMON_IMPORTER_IMPORTER_BRIDGE_H_

#include <stdint.h>

#include <string>
#include <vector>

#include "base/memory/ref_counted.h"
#include "build/build_config.h"
#include "components/favicon_base/favicon_usage_data.h"
#include "components/user_data_importer/common/importer_data_types.h"
#include "components/user_data_importer/common/importer_url_row.h"

class GURL;
struct ImportedEncryptedLogin;
struct ImporterAutofillFormDataEntry;

namespace user_data_importer {
struct ImportedBookmarkEntry;
}  // namespace user_data_importer

namespace importer {

// Why an import item could not be read. Sent over IPC as an int32: append
// only, never renumber. Errors are codes only: no paths, URLs or values.
enum class ImportItemError : int32_t {
  // The source file could not be copied, opened or read, or its copy failed
  // SQLite's quick_check. Usually the source browser is running and writing
  // it: "Quit <browser> and import again."
  kSourceUnreadable = 0,
  // The source file is larger than the importer's cap.
  kSourceTooLarge = 1,
  // The source file was read but is not in the expected format.
  kSourceMalformed = 2,
  kMaxValue = kSourceMalformed,
};

}  // namespace importer

class ImporterBridge : public base::RefCountedThreadSafe<ImporterBridge> {
 public:
  ImporterBridge();

  ImporterBridge(const ImporterBridge&) = delete;
  ImporterBridge& operator=(const ImporterBridge&) = delete;

  virtual void AddBookmarks(
      const std::vector<user_data_importer::ImportedBookmarkEntry>& bookmarks,
      const std::u16string& first_folder_name) = 0;

  virtual void AddHomePage(const GURL& home_page) = 0;

  virtual void SetFavicons(
      const favicon_base::FaviconUsageDataList& favicons) = 0;

  virtual void SetHistoryItems(
      const std::vector<user_data_importer::ImporterURLRow>& rows,
      user_data_importer::VisitSource visit_source) = 0;

  virtual void SetKeywords(
      const std::vector<user_data_importer::SearchEngineInfo>& search_engines,
      bool unique_on_host_and_path) = 0;

  virtual void SetPasswordForm(
      const user_data_importer::ImportedPasswordForm& form) = 0;

  virtual void SetAutofillFormData(
      const std::vector<ImporterAutofillFormDataEntry>& entries) = 0;

  // Chromium-family sources only: saved logins with their passwords still
  // encrypted. The browser decrypts them only after the user's consent and
  // imports them with PasswordImporter; it never writes them through
  // SetPasswordForm().
  virtual void SetEncryptedLogins(
      const std::vector<ImportedEncryptedLogin>& logins) = 0;

  // Notifies the coordinator that the import operation has begun.
  virtual void NotifyStarted() = 0;

  // Notifies the coordinator that the collection of data for the specified
  // item has begun.
  virtual void NotifyItemStarted(user_data_importer::ImportItem item) = 0;

  // Notifies the coordinator that the collection of data for the specified
  // item has completed.
  virtual void NotifyItemEnded(user_data_importer::ImportItem item) = 0;

  // Notifies the coordinator that `item` could not be read (fully or in
  // part). NotifyItemEnded() is still sent for the item afterwards.
  virtual void NotifyItemFailed(user_data_importer::ImportItem item,
                                importer::ImportItemError error) = 0;

  // Notifies the coordinator that the entire import operation has completed.
  virtual void NotifyEnded() = 0;

  // For InProcessImporters this calls l10n_util. For ExternalProcessImporters
  // this calls the set of strings we've ported over to the external process.
  // It's good to avoid having to create a separate ResourceBundle for the
  // external import process, since the importer only needs a few strings.
  virtual std::u16string GetLocalizedString(int message_id) = 0;

 protected:
  friend class base::RefCountedThreadSafe<ImporterBridge>;

  virtual ~ImporterBridge();
};

#endif  // CHROME_COMMON_IMPORTER_IMPORTER_BRIDGE_H_
