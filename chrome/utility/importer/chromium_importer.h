// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_UTILITY_IMPORTER_CHROMIUM_IMPORTER_H_
#define CHROME_UTILITY_IMPORTER_CHROMIUM_IMPORTER_H_

#include <stdint.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/types/expected.h"
#include "chrome/common/importer/imported_encrypted_login.h"
#include "chrome/common/importer/profile_import.mojom-forward.h"
#include "chrome/utility/importer/chromium_file_snapshot.h"
#include "chrome/utility/importer/importer.h"
#include "components/user_data_importer/common/imported_bookmark_entry.h"
#include "components/user_data_importer/common/importer_data_types.h"
#include "url/gurl.h"

namespace sql {
class Database;
}  // namespace sql

// Imports one profile of a Chromium-family browser (Chrome, Brave, Edge,
// Vivaldi, Opera, Arc, ...): bookmarks and their favicons, history, custom
// search engines, autofill entries and the home page.
//
// Every source file is read from a private copy (ChromiumFileSnapshot), never
// in place. Parsing is defensive: each file has a size cap, and a missing,
// unreadable or malformed file fails only the item that needed it.
//
// Passwords are never decrypted here: this process has no key. Encrypted
// login rows go to the browser process, which decrypts them only after the
// user's consent, and only when the browser asked for PASSWORDS at all.
class ChromiumImporter : public Importer {
 public:
  ChromiumImporter();
  ChromiumImporter(const ChromiumImporter&) = delete;
  ChromiumImporter& operator=(const ChromiumImporter&) = delete;

  // Called before StartImport for browser-verified workspace copies.
  void SetVerifiedWorkspaceBookmarks(
      chrome::mojom::VerifiedWorkspaceBookmarksPtr verified_bookmarks);

  // Importer:
  void StartImport(const user_data_importer::SourceProfile& source_profile,
                   uint16_t items,
                   ImporterBridge* bridge) override;

 private:
  ~ChromiumImporter() override;

  // Runs `import` between the start and end notifications for `item`, if
  // `item` was requested and the import is not cancelled.
  void RunItem(user_data_importer::ImportItem item,
               void (ChromiumImporter::*import)());

  void ImportHomePage();
  void ImportHistory();
  void ImportBookmarks();
  void ImportSearchEngines();
  void ImportAutofillFormData();
  void ImportPasswords();

  // Reads the encrypted rows of `Login Data` or `Login Data For Account`.
  void ReadLoginDatabase(std::string_view name,
                         std::vector<ImportedEncryptedLogin>* logins);

  // Reads `Bookmarks` or `AccountBookmarks` into `bookmarks`.
  bool ReadBookmarksFile(
      std::string_view name,
      std::vector<user_data_importer::ImportedBookmarkEntry>* bookmarks);
  bool ParseBookmarks(
      std::string_view contents,
      std::vector<user_data_importer::ImportedBookmarkEntry>* bookmarks);
  // Sends favicons for `page_urls` (in that order, up to a cap).
  void ImportFavicons(const std::vector<GURL>& page_urls);

  // Opens the copy of `Web Data` once and shares it between search engines
  // and autofill entries.
  base::expected<sql::Database*, ChromiumFileSnapshot::Error> GetWebData();

  // Reports `error` for `item`, unless the file was simply missing.
  void ReportSnapshotError(user_data_importer::ImportItem item,
                           ChromiumFileSnapshot::Error error);

  // The bookmark folder name: the browser, plus the profile when it has its
  // own name.
  std::u16string GetImportFolderName() const;

  user_data_importer::SourceProfile source_profile_;
  uint16_t items_ = 0;
  std::unique_ptr<ChromiumFileSnapshot> snapshot_;
  chrome::mojom::VerifiedWorkspaceBookmarksPtr verified_bookmarks_;
  std::optional<base::expected<std::unique_ptr<sql::Database>,
                               ChromiumFileSnapshot::Error>>
      web_data_;
};

#endif  // CHROME_UTILITY_IMPORTER_CHROMIUM_IMPORTER_H_
