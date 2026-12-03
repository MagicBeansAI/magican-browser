// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_password_import_session.h"

#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/thread_pool.h"
#include "build/build_config.h"
#include "chrome/browser/affiliations/affiliation_service_factory.h"
#include "chrome/browser/password_manager/factories/account_password_store_factory.h"
#include "chrome/browser/password_manager/factories/profile_password_store_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/importer/chromium_browser_registry.h"
#include "chrome/common/importer/imported_encrypted_login.h"
#include "components/keyed_service/core/service_access_type.h"
#include "components/password_manager/core/browser/import/csv_password.h"
#include "components/password_manager/core/browser/import/password_importer.h"
#include "components/password_manager/core/browser/password_form.h"
#include "components/password_manager/core/browser/password_store/password_store_interface.h"
#include "components/password_manager/core/browser/ui/saved_passwords_presenter.h"
#include "components/user_data_importer/common/importer_data_types.h"
#include "crypto/secure_util.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/importer/chromium_safe_storage_mac.h"
#endif

namespace {

using Outcome = ChromiumPasswordImportSession::Outcome;

// Chromium's PasswordForm::Scheme::kHtml as stored in `logins.scheme`. Only
// these are website logins a CSV row can express.
constexpr int32_t kHtmlScheme = 0;

Outcome OutcomeForKeyStatus(importer::SafeStorageKeyStatus status) {
  switch (status) {
    case importer::SafeStorageKeyStatus::kDenied:
      return Outcome::kSkippedKeychainDenied;
    case importer::SafeStorageKeyStatus::kNotFound:
      return Outcome::kSkippedNoKey;
    case importer::SafeStorageKeyStatus::kLocked:
      return Outcome::kSkippedKeychainLocked;
    case importer::SafeStorageKeyStatus::kError:
      return Outcome::kSkippedKeychainError;
  }
  return Outcome::kSkippedKeychainError;
}

// Passwords never leave PasswordImporter's results: the import page shows
// site and username only.
std::vector<password_manager::ImportEntry> WithoutPasswords(
    std::vector<password_manager::ImportEntry> entries) {
  for (password_manager::ImportEntry& entry : entries) {
    crypto::SecureZeroBuffer(base::as_writable_byte_span(entry.password));
    entry.password.clear();
  }
  return entries;
}

// The key reader used outside tests: the source browser's Safe Storage item,
// named by the registry, read from the macOS keychain.
ChromiumPasswordImportSession::KeyReader MakeKeychainKeyReader(
    const user_data_importer::SourceProfile& source) {
  const importer::ChromiumBrowserInfo* browser =
      importer::FindChromiumBrowser(source.browser_id);
#if BUILDFLAG(IS_MAC)
  if (browser) {
    return base::BindOnce(
        [](std::string service, std::string account) {
          return importer::ReadChromiumSafeStorageKeyFromDefaultKeychain(
              service, account);
        },
        std::string(browser->keychain_service),
        std::string(browser->keychain_account));
  }
#else
  std::ignore = browser;
#endif
  return base::BindOnce([]() -> base::expected<importer::SafeStorageKey,
                                               importer::SafeStorageKeyStatus> {
    return base::unexpected(importer::SafeStorageKeyStatus::kError);
  });
}

}  // namespace

struct ChromiumPasswordImportSession::DecryptResult {
  DecryptResult() = default;
  DecryptResult(DecryptResult&&) = default;
  DecryptResult& operator=(DecryptResult&&) = default;
  ~DecryptResult() = default;

  std::optional<importer::SafeStorageKeyStatus> key_error;
  std::vector<password_manager::CSVPassword> passwords;
  size_t undecryptable = 0;
};

ChromiumPasswordImportSession::Summary::Summary() = default;
ChromiumPasswordImportSession::Summary::Summary(const Summary&) = default;
ChromiumPasswordImportSession::Summary&
ChromiumPasswordImportSession::Summary::operator=(const Summary&) = default;
ChromiumPasswordImportSession::Summary::~Summary() = default;

// static
std::unique_ptr<ChromiumPasswordImportSession>
ChromiumPasswordImportSession::CreateAfterUserConsent(
    Profile* target,
    const user_data_importer::SourceProfile& source,
    SummaryCallback callback) {
  CHECK(target);
  auto presenter = std::make_unique<password_manager::SavedPasswordsPresenter>(
      AffiliationServiceFactory::GetForProfile(target),
      ProfilePasswordStoreFactory::GetForProfile(
          target, ServiceAccessType::EXPLICIT_ACCESS),
      AccountPasswordStoreFactory::GetForProfile(
          target, ServiceAccessType::EXPLICIT_ACCESS));
  return std::make_unique<ChromiumPasswordImportSession>(
      std::move(presenter), MakeKeychainKeyReader(source), std::move(callback));
}

ChromiumPasswordImportSession::ChromiumPasswordImportSession(
    std::unique_ptr<password_manager::SavedPasswordsPresenter> presenter,
    KeyReader key_reader,
    SummaryCallback callback)
    : presenter_(std::move(presenter)),
      importer_(
          std::make_unique<password_manager::PasswordImporter>(*presenter_)),
      key_reader_(std::move(key_reader)),
      callback_(std::move(callback)) {
  // PasswordImporter compares against the saved passwords, so they must be
  // loaded before it runs.
  presenter_->Init(
      base::BindOnce(&ChromiumPasswordImportSession::OnPresenterReady,
                     weak_ptr_factory_.GetWeakPtr()));
}

ChromiumPasswordImportSession::~ChromiumPasswordImportSession() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // The importer refers to the presenter.
  importer_.reset();
}

void ChromiumPasswordImportSession::OnEncryptedLogins(
    const std::vector<ImportedEncryptedLogin>& logins) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (logins_received_ || finished_) {
    return;
  }
  logins_received_ = true;
  summary_.rows_read = logins.size();

  std::vector<ImportedEncryptedLogin> rows;
  for (const ImportedEncryptedLogin& login : logins) {
    if (login.blocked_by_user) {
      ++summary_.blocklisted_skipped;
      continue;
    }
    // HTTP auth, federated (no password) and username-only rows don't fit a
    // website login.
    if (login.scheme != kHtmlScheme || login.encrypted_password.empty() ||
        login.origin_url.empty()) {
      ++summary_.unsupported_skipped;
      continue;
    }
    rows.push_back(login);
  }
  if (rows.empty()) {
    // Nothing worth a keychain prompt.
    Finish(Outcome::kNothingToImport);
    return;
  }

  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::USER_BLOCKING,
       base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&ChromiumPasswordImportSession::DecryptOnWorker,
                     std::move(key_reader_), std::move(rows)),
      base::BindOnce(&ChromiumPasswordImportSession::OnDecrypted,
                     weak_ptr_factory_.GetWeakPtr()));
}

void ChromiumPasswordImportSession::OnSourceReadFinished(bool read_failed) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (logins_received_ || finished_) {
    return;
  }
  Finish(read_failed ? Outcome::kSourceUnreadable : Outcome::kNothingToImport);
}

void ChromiumPasswordImportSession::ResolveConflicts(
    const std::vector<int>& selected_ids) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!awaiting_conflicts_ ||
      !importer_->IsState(
          password_manager::PasswordImporter::kUserInteractionRequired)) {
    return;
  }
  // Only ids that were offered: PasswordImporter CHECKs the range.
  std::vector<int> valid_ids;
  for (int id : selected_ids) {
    if (id >= 0 && static_cast<size_t>(id) < summary_.conflicts.size()) {
      valid_ids.push_back(id);
    }
  }
  awaiting_conflicts_ = false;
  importer_->ContinueImport(
      valid_ids, base::BindOnce(&ChromiumPasswordImportSession::OnImportResults,
                                weak_ptr_factory_.GetWeakPtr()));
}

base::WeakPtr<ChromiumPasswordImportSession>
ChromiumPasswordImportSession::GetWeakPtr() {
  return weak_ptr_factory_.GetWeakPtr();
}

// static
ChromiumPasswordImportSession::DecryptResult
ChromiumPasswordImportSession::DecryptOnWorker(
    KeyReader key_reader,
    std::vector<ImportedEncryptedLogin> rows) {
  DecryptResult result;
  base::expected<importer::SafeStorageKey, importer::SafeStorageKeyStatus> key =
      std::move(key_reader).Run();
  if (!key.has_value()) {
    result.key_error = key.error();
    return result;
  }
  for (const ImportedEncryptedLogin& row : rows) {
    std::optional<std::string> password =
        importer::DecryptChromiumPasswordV10(*key, row.encrypted_password);
    if (!password || password->empty()) {
      ++result.undecryptable;
      continue;
    }
    result.passwords.emplace_back(
        GURL(row.origin_url), base::UTF16ToUTF8(row.username), *password,
        /*note=*/std::string(), password_manager::CSVPassword::Status::kOK);
    crypto::SecureZeroBuffer(base::as_writable_byte_span(*password));
  }
  // `key` is zeroed here, before the result leaves this thread.
  return result;
}

void ChromiumPasswordImportSession::OnPresenterReady() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  presenter_ready_ = true;
  MaybeStartImport();
}

void ChromiumPasswordImportSession::OnDecrypted(DecryptResult result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (finished_) {
    return;
  }
  if (result.key_error) {
    summary_.offer_csv_fallback = true;
    Finish(OutcomeForKeyStatus(*result.key_error));
    return;
  }
  summary_.undecryptable = result.undecryptable;
  if (result.passwords.empty()) {
    summary_.offer_csv_fallback = true;
    Finish(Outcome::kNothingDecrypted);
    return;
  }

  // The same login can be in both login databases.
  std::set<std::tuple<std::string, std::string, std::string>> seen;
  for (password_manager::CSVPassword& password : result.passwords) {
    const std::string url =
        password.GetURL().has_value() ? password.GetURL()->spec() : "";
    if (!seen.emplace(url, password.GetUsername(), password.GetPassword())
             .second) {
      ++summary_.duplicates_in_source;
      continue;
    }
    pending_passwords_.push_back(std::move(password));
  }
  MaybeStartImport();
}

void ChromiumPasswordImportSession::MaybeStartImport() {
  if (!presenter_ready_ || pending_passwords_.empty() || finished_) {
    return;
  }
  importer_->Import(
      pending_passwords_, password_manager::PasswordForm::Store::kProfileStore,
      base::BindOnce(&ChromiumPasswordImportSession::OnImportResults,
                     weak_ptr_factory_.GetWeakPtr()));
  // PasswordImporter keeps its own copy until it is done.
  pending_passwords_.clear();
  pending_passwords_.shrink_to_fit();
}

void ChromiumPasswordImportSession::OnImportResults(
    const password_manager::ImportResults& results) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  switch (results.status) {
    case password_manager::ImportResults::CONFLICTS:
      summary_.conflicts = WithoutPasswords(results.displayed_entries);
      awaiting_conflicts_ = true;
      if (callback_) {
        Summary conflicts = summary_;
        conflicts.outcome = Outcome::kConflicts;
        callback_.Run(conflicts);
      }
      return;
    case password_manager::ImportResults::SUCCESS:
      summary_.imported = results.number_imported;
      // On success, displayed entries are the rows PasswordImporter rejected.
      summary_.invalid_rows = results.displayed_entries.size();
      summary_.conflicts.clear();
      Finish(Outcome::kImported);
      return;
    default:
      summary_.conflicts.clear();
      Finish(Outcome::kImportFailed);
      return;
  }
}

void ChromiumPasswordImportSession::Finish(Outcome outcome) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (finished_) {
    return;
  }
  finished_ = true;
  pending_passwords_.clear();
  summary_.outcome = outcome;
  if (callback_) {
    callback_.Run(summary_);
  }
}
