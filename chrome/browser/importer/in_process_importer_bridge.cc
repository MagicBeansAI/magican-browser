// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/in_process_importer_bridge.h"

#include <stddef.h>

#include <algorithm>
#include <iterator>

#include "base/functional/bind.h"
#include "base/memory/scoped_refptr.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "build/build_config.h"
#include "chrome/browser/importer/chromium_password_import_session.h"
#include "chrome/browser/importer/external_process_importer_host.h"
#include "chrome/browser/search_engines/ui_thread_search_terms_data.h"
#include "chrome/common/importer/imported_encrypted_login.h"
#include "chrome/common/importer/importer_autofill_form_data_entry.h"
#include "components/autofill/core/browser/webdata/autocomplete/autocomplete_entry.h"
#include "components/favicon_base/favicon_usage_data.h"
#include "components/password_manager/core/browser/password_form.h"
#include "components/password_manager/core/browser/password_string.h"
#include "components/search_engines/template_url.h"
#include "components/search_engines/template_url_parser.h"
#include "components/search_engines/template_url_prepopulate_data.h"
#include "components/user_data_importer/common/imported_bookmark_entry.h"
#include "ui/base/l10n/l10n_util.h"

namespace {

history::URLRows ConvertImporterURLRowsToHistoryURLRows(
    const std::vector<user_data_importer::ImporterURLRow>& rows) {
  history::URLRows converted;
  converted.reserve(rows.size());
  for (auto it = rows.begin(); it != rows.end(); ++it) {
    history::URLRow row(it->url);
    row.set_title(it->title);
    row.set_visit_count(it->visit_count);
    row.set_typed_count(it->typed_count);
    row.set_last_visit(it->last_visit);
    row.set_hidden(it->hidden);
    converted.push_back(row);
  }
  return converted;
}

history::VisitSource ConvertImporterVisitSourceToHistoryVisitSource(
    user_data_importer::VisitSource visit_source) {
  switch (visit_source) {
    case user_data_importer::VISIT_SOURCE_BROWSED:
      return history::SOURCE_BROWSED;
    case user_data_importer::VISIT_SOURCE_FIREFOX_IMPORTED:
      return history::SOURCE_FIREFOX_IMPORTED;
    case user_data_importer::VISIT_SOURCE_IE_IMPORTED:
      return history::SOURCE_IE_IMPORTED;
    case user_data_importer::VISIT_SOURCE_SAFARI_IMPORTED:
      return history::SOURCE_SAFARI_IMPORTED;
    case user_data_importer::VISIT_SOURCE_BROWSER_IMPORTED:
      return history::SOURCE_BROWSER_IMPORTED;
  }
  NOTREACHED();
}

password_manager::PasswordForm::Scheme ConvertToPasswordFormScheme(
    user_data_importer::ImportedPasswordForm::Scheme scheme) {
  switch (scheme) {
    case user_data_importer::ImportedPasswordForm::Scheme::kHtml:
      return password_manager::PasswordForm::Scheme::kHtml;
    case user_data_importer::ImportedPasswordForm::Scheme::kBasic:
      return password_manager::PasswordForm::Scheme::kBasic;
  }

  NOTREACHED();
}

password_manager::PasswordForm ConvertImportedPasswordForm(
    const user_data_importer::ImportedPasswordForm& form) {
  password_manager::PasswordForm result;
  result.scheme = ConvertToPasswordFormScheme(form.scheme);
  result.signon_realm = form.signon_realm;
  result.url = form.url;
  result.action = form.action;
  result.username_element = form.username_element;
  result.username_value = form.username_value;
  result.password_element = form.password_element;
  // TODO(crbug.com/513276101): Explicit construction of std::u16string
  // R-Value to be removed once ImportedPasswordForm converted to use
  // PasswordString
  result.password_value =
      password_manager::PasswordString(std::u16string(form.password_value));
  result.blocked_by_user = form.blocked_by_user;
  return result;
}

// Attempts to create a TemplateURL from the provided data. |title| is optional.
// If TemplateURL creation fails, returns null.
std::unique_ptr<TemplateURL> CreateTemplateURL(const std::u16string& url,
                                               const std::u16string& keyword,
                                               const std::u16string& title) {
  if (url.empty() || keyword.empty())
    return nullptr;
  TemplateURLData data;
  data.SetKeyword(keyword);
  // We set short name by using the title if it exists.
  // Otherwise, we use the shortcut.
  data.SetShortName(title.empty() ? keyword : title);
  data.SetURL(TemplateURLRef::DisplayURLToURLRef(url));
  return std::make_unique<TemplateURL>(data);
}

}  // namespace

InProcessImporterBridge::InProcessImporterBridge(
    ProfileWriter* writer,
    base::WeakPtr<ExternalProcessImporterHost> host) : writer_(writer),
                                                       host_(host) {
}

void InProcessImporterBridge::AddBookmarks(
    const std::vector<user_data_importer::ImportedBookmarkEntry>& bookmarks,
    const std::u16string& first_folder_name) {
  if (!chromium_source_key_.empty()) {
    chromium_run_.bookmarks_count += bookmarks.size();
    for (const user_data_importer::ImportedBookmarkEntry& bookmark :
         bookmarks) {
      chromium_run_.newest_bookmark =
          std::max(chromium_run_.newest_bookmark, bookmark.creation_time);
    }
    writer_->AddBookmarksUnderImportRoot(bookmarks, first_folder_name,
                                         chromium_source_key_,
                                         require_complete_copy_);
    return;
  }
  writer_->AddBookmarks(bookmarks, first_folder_name);
}

void InProcessImporterBridge::AddHomePage(const GURL& home_page) {
  // The Chromium importer only sends a home page the source actually used
  // instead of the New Tab page; keep it active here too.
  if (is_chromium_source_) {
    writer_->AddHomepageAndUseIt(home_page);
    return;
  }
  writer_->AddHomepage(home_page);
}

void InProcessImporterBridge::SetFavicons(
    const favicon_base::FaviconUsageDataList& favicons) {
  writer_->AddFavicons(favicons);
}

void InProcessImporterBridge::SetHistoryItems(
    const std::vector<user_data_importer::ImporterURLRow>& rows,
    user_data_importer::VisitSource visit_source) {
  history::URLRows converted_rows =
      ConvertImporterURLRowsToHistoryURLRows(rows);
  history::VisitSource converted_visit_source =
      ConvertImporterVisitSourceToHistoryVisitSource(visit_source);
  if (!chromium_source_key_.empty()) {
    // The ledger's history watermark may only move once the backend says the
    // rows are on disk; until then the run is not recorded.
    base::Time newest;
    for (const user_data_importer::ImporterURLRow& row : rows) {
      newest = std::max(newest, row.last_visit);
    }
    ++pending_history_writes_;
    writer_->AddImportedHistoryPages(
        converted_rows, converted_visit_source,
        base::BindOnce(&InProcessImporterBridge::OnHistoryWritten,
                       base::WrapRefCounted(this), newest));
    return;
  }
  writer_->AddHistoryPage(converted_rows, converted_visit_source);
}

void InProcessImporterBridge::SetKeywords(
    const std::vector<user_data_importer::SearchEngineInfo>& search_engines,
    bool unique_on_host_and_path) {
  if (!chromium_source_key_.empty()) {
    chromium_run_.search_engines_count += search_engines.size();
  }
  TemplateURLService::OwnedTemplateURLVector owned_template_urls;
  for (const auto& search_engine : search_engines) {
    std::unique_ptr<TemplateURL> owned_template_url = CreateTemplateURL(
        search_engine.url, search_engine.keyword, search_engine.display_name);
    if (owned_template_url)
      owned_template_urls.push_back(std::move(owned_template_url));
  }
  writer_->AddKeywords(std::move(owned_template_urls), unique_on_host_and_path);
}

void InProcessImporterBridge::SetPasswordForm(
    const user_data_importer::ImportedPasswordForm& form) {
  // Chromium-family passwords only ever arrive encrypted, through
  // SetEncryptedLogins() and the consented session. A plaintext form for such
  // an import is not expected and is never written.
  if (is_chromium_source_) {
    return;
  }
  writer_->AddPasswordForm(ConvertImportedPasswordForm(form));
}

void InProcessImporterBridge::SetAutofillFormData(
    const std::vector<ImporterAutofillFormDataEntry>& entries) {
  if (!chromium_source_key_.empty()) {
    chromium_run_.autofill_count += entries.size();
  }
  std::vector<autofill::AutocompleteEntry> autocomplete_entries;
  for (const ImporterAutofillFormDataEntry& entry : entries) {
    // Using method c_str() in order to avoid data which contains null
    // terminating symbols.
    const std::u16string name = entry.name.c_str();
    const std::u16string value = entry.value.c_str();
    if (name.empty() || value.empty())
      continue;
    autocomplete_entries.emplace_back(autofill::AutocompleteKey(name, value),
                                      entry.first_used, entry.last_used);
  }

  writer_->AddAutocompleteFormDataEntries(autocomplete_entries);
}

void InProcessImporterBridge::SetEncryptedLogins(
    const std::vector<ImportedEncryptedLogin>& logins) {
  // Never through ProfileWriter::AddPasswordForm(), which would overwrite
  // saved passwords silently: the session decrypts after consent and imports
  // through PasswordImporter, which hands conflicts to the user.
  if (chromium_password_session_) {
    chromium_password_session_->OnEncryptedLogins(logins);
  }
}

void InProcessImporterBridge::NotifyStarted() {
  host_->NotifyImportStarted();
}

void InProcessImporterBridge::NotifyItemStarted(
    user_data_importer::ImportItem item) {
  host_->NotifyImportItemStarted(item);
}

void InProcessImporterBridge::NotifyItemEnded(
    user_data_importer::ImportItem item) {
  ended_items_ |= item;
  host_->NotifyImportItemEnded(item);
}

void InProcessImporterBridge::NotifyItemFailed(
    user_data_importer::ImportItem item,
    importer::ImportItemError error) {
  failed_items_ |= item;
  host_->NotifyImportItemFailed(item, error);
}

void InProcessImporterBridge::OnImportFinished(bool succeeded) {
  if (chromium_password_session_) {
    chromium_password_session_->OnSourceReadFinished(
        !succeeded || (failed_items_ & user_data_importer::PASSWORDS));
  }
  if (chromium_source_key_.empty() || !succeeded) {
    return;
  }
  import_finished_ = true;
  MaybeRecordLedger();
}

void InProcessImporterBridge::OnHistoryWritten(
    base::Time newest_visit,
    const history::AddPagesResult& result) {
  --pending_history_writes_;
  if (result.failed > 0) {
    // Some rows are not stored: keep the old watermark so the next import
    // reads them again.
    history_write_failed_ = true;
  } else {
    // Expired rows can never be stored and already-present ones are there:
    // both are behind the watermark legitimately.
    chromium_run_.newest_history_visit =
        std::max(chromium_run_.newest_history_visit, newest_visit);
  }
  chromium_run_.history_count += result.visits_added;
  MaybeRecordLedger();
}

void InProcessImporterBridge::MaybeRecordLedger() {
  if (!host_ || !import_finished_ || pending_history_writes_ > 0 ||
      ledger_recorded_) {
    return;
  }
  ledger_recorded_ = true;
  chromium_run_.clean_items = ended_items_ & ~failed_items_;
  if (history_write_failed_) {
    chromium_run_.clean_items &= ~user_data_importer::HISTORY;
  }
  writer_->RecordChromiumImport(chromium_source_key_, chromium_run_);
  if (notify_end_pending_) {
    if (history_write_failed_) {
      host_->NotifyImportItemFailed(user_data_importer::HISTORY,
                                    importer::ImportItemError::kSourceUnreadable);
    }
    host_->NotifyImportEnded(!history_write_failed_);
  }
}

void InProcessImporterBridge::NotifyEnded() {
  if (!host_) {
    return;
  }
  if (!chromium_source_key_.empty() && import_finished_ &&
      pending_history_writes_ > 0) {
    notify_end_pending_ = true;
    return;
  }
  if (history_write_failed_ && import_finished_) {
    host_->NotifyImportItemFailed(user_data_importer::HISTORY,
                                  importer::ImportItemError::kSourceUnreadable);
  }
  host_->NotifyImportEnded(import_finished_ && !history_write_failed_);
}

std::u16string InProcessImporterBridge::GetLocalizedString(int message_id) {
  return l10n_util::GetStringUTF16(message_id);
}

InProcessImporterBridge::~InProcessImporterBridge() = default;
