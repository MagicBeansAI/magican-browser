// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_IMPORTER_IN_PROCESS_IMPORTER_BRIDGE_H_
#define CHROME_BROWSER_IMPORTER_IN_PROCESS_IMPORTER_BRIDGE_H_

#include <string>
#include <utility>
#include <vector>

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "build/build_config.h"
#include "chrome/browser/importer/chromium_import_ledger.h"
#include "chrome/browser/importer/profile_writer.h"
#include "chrome/common/importer/importer_bridge.h"

class ChromiumPasswordImportSession;
class GURL;
class ExternalProcessImporterHost;

namespace user_data_importer {
struct ImportedBookmarkEntry;
}  // namespace user_data_importer

class InProcessImporterBridge : public ImporterBridge {
 public:
  InProcessImporterBridge(ProfileWriter* writer,
                          base::WeakPtr<ExternalProcessImporterHost> host);

  InProcessImporterBridge(const InProcessImporterBridge&) = delete;
  InProcessImporterBridge& operator=(const InProcessImporterBridge&) = delete;

  // Begin ImporterBridge implementation:
  void AddBookmarks(
      const std::vector<user_data_importer::ImportedBookmarkEntry>& bookmarks,
      const std::u16string& first_folder_name) override;

  void AddHomePage(const GURL& home_page) override;

  void SetFavicons(const favicon_base::FaviconUsageDataList& favicons) override;

  void SetHistoryItems(
      const std::vector<user_data_importer::ImporterURLRow>& rows,
      user_data_importer::VisitSource visit_source) override;

  void SetKeywords(
      const std::vector<user_data_importer::SearchEngineInfo>& search_engines,
      bool unique_on_host_and_path) override;

  void SetPasswordForm(
      const user_data_importer::ImportedPasswordForm& form) override;

  void SetAutofillFormData(
      const std::vector<ImporterAutofillFormDataEntry>& entries) override;

  void SetEncryptedLogins(
      const std::vector<ImportedEncryptedLogin>& logins) override;

  void NotifyStarted() override;
  void NotifyItemStarted(user_data_importer::ImportItem item) override;
  void NotifyItemEnded(user_data_importer::ImportItem item) override;
  void NotifyItemFailed(user_data_importer::ImportItem item,
                        importer::ImportItemError error) override;
  void NotifyEnded() override;

  std::u16string GetLocalizedString(int message_id) override;
  // End ImporterBridge implementation.

  // Marks this import as a Chromium-family (TYPE_CHROMIUM) import: its
  // passwords only ever arrive encrypted, so SetPasswordForm() is refused
  // whatever the source key holds.
  void mark_chromium_source() {
    is_chromium_source_ = true;
    // History write results and the ledger record can arrive after the
    // import host (which owns the writer) is gone.
    writer_ref_ = base::WrapRefCounted(writer_.get());
  }

  // Marks this import as coming from the Chromium-family source profile
  // `source_key` (MakeChromiumImportSourceKey()). Its bookmarks then go under
  // the source's import root, deduplicated, instead of AddBookmarks().
  void set_chromium_source_key(std::string source_key,
                               bool require_complete_copy) {
    chromium_source_key_ = std::move(source_key);
    require_complete_copy_ = require_complete_copy;
  }

  // The consented password session that receives this import's encrypted
  // logins. Without one, encrypted logins are dropped unread.
  void set_chromium_password_session(
      base::WeakPtr<ChromiumPasswordImportSession> session) {
    chromium_password_session_ = std::move(session);
  }

  // Called once the import process reports the end of the import (not on
  // cancel). For a Chromium-family source that finished, records the run in
  // the target profile's import ledger.
  void OnImportFinished(bool succeeded);

 private:
  ~InProcessImporterBridge() override;

  // A history batch reached the backend and was committed (or failed).
  void OnHistoryWritten(base::Time newest_visit,
                        const history::AddPagesResult& result);
  // Records the run once the import finished and every history write
  // answered.
  void MaybeRecordLedger();

  const raw_ptr<ProfileWriter, DanglingUntriaged> writer_;  // weak
  const base::WeakPtr<ExternalProcessImporterHost> host_;
  bool is_chromium_source_ = false;
  std::string chromium_source_key_;
  bool require_complete_copy_ = false;
  base::WeakPtr<ChromiumPasswordImportSession> chromium_password_session_;
  // What this Chromium-family import has seen so far, for the ledger.
  importer::ChromiumImportRunSummary chromium_run_;
  uint16_t ended_items_ = 0;
  scoped_refptr<ProfileWriter> writer_ref_;
  int pending_history_writes_ = 0;
  bool history_write_failed_ = false;
  bool import_finished_ = false;
  bool notify_end_pending_ = false;
  bool ledger_recorded_ = false;
  uint16_t failed_items_ = 0;
};

#endif  // CHROME_BROWSER_IMPORTER_IN_PROCESS_IMPORTER_BRIDGE_H_
