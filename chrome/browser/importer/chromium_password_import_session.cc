// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_password_import_session.h"

#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/memory/ptr_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/thread_pool.h"
#include "build/build_config.h"
#include "chrome/browser/affiliations/affiliation_service_factory.h"
#include "chrome/browser/importer/chromium_safe_storage_key_cache.h"
#include "chrome/browser/password_manager/factories/account_password_store_factory.h"
#include "chrome/browser/password_manager/factories/profile_password_store_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/importer/chromium_browser_registry.h"
#include "components/keyed_service/core/service_access_type.h"
#include "components/password_manager/core/browser/import/csv_password.h"
#include "components/password_manager/core/browser/import/password_importer.h"
#include "components/password_manager/core/browser/password_form.h"
#include "components/password_manager/core/browser/password_store/password_store_interface.h"
#include "components/password_manager/core/browser/ui/credential_ui_entry.h"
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

// Zeroes the plaintext of `passwords`, then empties the vector. CSVPassword
// only exposes a const reference; the objects themselves are not const.
void ZeroAndClear(std::vector<password_manager::CSVPassword>& passwords) {
  for (password_manager::CSVPassword& password : passwords) {
    std::string& plaintext = const_cast<std::string&>(password.GetPassword());
    crypto::SecureZeroBuffer(base::as_writable_byte_span(plaintext));
  }
  passwords.clear();
}

// The key reader used outside tests: the source browser's Safe Storage item,
// named by the registry, read from the macOS keychain.
importer::SafeStorageKeyReader MakeKeychainKeyReader(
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
  // A result dropped unread (session gone, cancelled) still zeroes.
  ~DecryptResult() { ZeroAndClear(passwords); }

  bool cancelled = false;
  bool wrong_key = false;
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
    base::PassKey<magican::ImportPageHandler>,
    Profile* target,
    const user_data_importer::SourceProfile& source,
    scoped_refptr<ChromiumSafeStorageKeyCache> key_cache,
    SummaryCallback callback) {
  CHECK(target);
  if (!key_cache) {
    key_cache = base::MakeRefCounted<ChromiumSafeStorageKeyCache>();
  }
  auto presenter = std::make_unique<password_manager::SavedPasswordsPresenter>(
      AffiliationServiceFactory::GetForProfile(target),
      ProfilePasswordStoreFactory::GetForProfile(
          target, ServiceAccessType::EXPLICIT_ACCESS),
      AccountPasswordStoreFactory::GetForProfile(
          target, ServiceAccessType::EXPLICIT_ACCESS));
  // One keychain read per browser for the whole run.
  KeyReader key_reader = base::BindOnce(&ChromiumSafeStorageKeyCache::GetOrRead,
                                        std::move(key_cache), source.browser_id,
                                        MakeKeychainKeyReader(source));
  return base::WrapUnique(new ChromiumPasswordImportSession(
      std::move(presenter), std::move(key_reader), source, target,
      std::move(callback)));
}

// static
std::unique_ptr<ChromiumPasswordImportSession>
ChromiumPasswordImportSession::CreateForTesting(
    std::unique_ptr<password_manager::SavedPasswordsPresenter> presenter,
    KeyReader key_reader,
    const user_data_importer::SourceProfile& source,
    const Profile* target,
    SummaryCallback callback) {
  return base::WrapUnique(new ChromiumPasswordImportSession(
      std::move(presenter), std::move(key_reader), source, target,
      std::move(callback)));
}

ChromiumPasswordImportSession::ChromiumPasswordImportSession(
    std::unique_ptr<password_manager::SavedPasswordsPresenter> presenter,
    KeyReader key_reader,
    const user_data_importer::SourceProfile& source,
    const Profile* target,
    SummaryCallback callback)
    : browser_id_(source.browser_id),
      profile_dir_(source.profile_dir),
      target_profile_(target),
      presenter_(std::move(presenter)),
      importer_(
          std::make_unique<password_manager::PasswordImporter>(*presenter_)),
      key_reader_(std::move(key_reader)),
      callback_(std::move(callback)),
      cancelled_(base::MakeRefCounted<CancelFlag>()) {
  // Saved passwords and "never save" sites must be loaded before rows are
  // filtered and before PasswordImporter compares against them.
  presenter_->Init(
      base::BindOnce(&ChromiumPasswordImportSession::OnPresenterReady,
                     weak_ptr_factory_.GetWeakPtr()));
}

ChromiumPasswordImportSession::~ChromiumPasswordImportSession() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // A worker task still queued must not read the keychain any more.
  cancelled_->data = true;
  // The importer refers to the presenter.
  importer_.reset();
}

bool ChromiumPasswordImportSession::IsBoundTo(
    const user_data_importer::SourceProfile& source,
    const Profile* target) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return !finished_ && !logins_received_ && !browser_id_.empty() &&
         !profile_dir_.empty() && browser_id_ == source.browser_id &&
         profile_dir_ == source.profile_dir && target &&
         target_profile_ == target;
}

void ChromiumPasswordImportSession::OnEncryptedLogins(
    const std::vector<ImportedEncryptedLogin>& logins) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (logins_received_ || finished_) {
    return;
  }
  logins_received_ = true;
  summary_.rows_read = logins.size();

  // Keep the candidates together until we know which copy of this login can
  // be read. Only one password from each group can reach PasswordImporter.
  std::map<std::pair<std::string, std::u16string>, size_t> group_index;
  for (const ImportedEncryptedLogin& login : logins) {
    if (login.blocked_by_user) {
      ++summary_.blocklisted_skipped;
      continue;
    }
    // HTTP auth, federated (no password) and username-only rows don't fit a
    // website login.
    if (login.scheme != kHtmlScheme || login.encrypted_password.empty() ||
        login.origin_url.empty() || login.signon_realm.empty()) {
      ++summary_.unsupported_skipped;
      continue;
    }
    auto [it, inserted] = group_index.emplace(
        std::make_pair(login.signon_realm, login.username),
        pending_groups_.size());
    if (inserted) {
      pending_groups_.emplace_back();
    } else {
      ++summary_.duplicates_in_source;
    }
    pending_groups_[it->second].push_back(login);
  }

  if (pending_groups_.empty()) {
    // Nothing worth a keychain prompt.
    Finish(Outcome::kNothingToImport);
    return;
  }
  MaybeStartDecrypt();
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
  if (!awaiting_conflicts_ || !importer_ ||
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

void ChromiumPasswordImportSession::Cancel() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (finished_) {
    return;
  }
  cancelled_->data = true;
  // Drops replies still on their way (decryption, import results).
  weak_ptr_factory_.InvalidateWeakPtrs();
  pending_groups_.clear();
  awaiting_conflicts_ = false;
  // PasswordImporter keeps every decrypted row while conflicts wait: free it
  // now rather than when the owner gets round to destroying the session.
  importer_.reset();
  Finish(Outcome::kCancelled);
}

base::WeakPtr<ChromiumPasswordImportSession>
ChromiumPasswordImportSession::GetWeakPtr() {
  return weak_ptr_factory_.GetWeakPtr();
}

// static
ChromiumPasswordImportSession::DecryptResult
ChromiumPasswordImportSession::DecryptOnWorker(
    KeyReader key_reader,
    scoped_refptr<CancelFlag> cancelled,
    std::vector<LoginCandidates> groups) {
  DecryptResult result;
  // Cancelled before the task ran: no keychain prompt.
  if (cancelled->data) {
    result.cancelled = true;
    return result;
  }
  base::expected<importer::SafeStorageKey, importer::SafeStorageKeyStatus> key =
      std::move(key_reader).Run();
  if (cancelled->data) {
    result.cancelled = true;
    return result;
  }
  if (!key.has_value()) {
    result.key_error = key.error();
    return result;
  }
  result.passwords.reserve(groups.size());
  for (LoginCandidates& group : groups) {
    std::ranges::stable_sort(group, std::ranges::greater{},
                             &ImportedEncryptedLogin::recency);
    for (const ImportedEncryptedLogin& row : group) {
      std::optional<std::string> password =
          importer::DecryptChromiumPasswordV10(*key, row.encrypted_password);
      if (!password) {
        continue;
      }
      result.passwords.emplace_back(
          GURL(row.origin_url), base::UTF16ToUTF8(row.username), *password,
          /*note=*/std::string(), password_manager::CSVPassword::Status::kOK);
      crypto::SecureZeroBuffer(base::as_writable_byte_span(*password));
      break;
    }
  }
  // Count only logins with no usable copy. A wrong key fails almost every
  // group, while a good key may fail a few groups with older credentials.
  result.undecryptable = groups.size() - result.passwords.size();
  const size_t threshold = std::max(kMaxUndecryptableRows, groups.size() / 10);
  if (result.passwords.empty() || result.undecryptable > threshold) {
    result.wrong_key = true;
    ZeroAndClear(result.passwords);
  }
  // `key` is zeroed here, before the result leaves this thread.
  return result;
}

void ChromiumPasswordImportSession::OnPresenterReady() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  presenter_ready_ = true;
  MaybeStartDecrypt();
}

void ChromiumPasswordImportSession::MaybeStartDecrypt() {
  if (!presenter_ready_ || pending_groups_.empty() || decrypt_started_ ||
      finished_) {
    return;
  }

  // Sites the target profile was told never to save passwords for.
  std::set<std::string> blocked_realms;
  for (const password_manager::CredentialUIEntry& entry :
       presenter_->GetBlockedSites()) {
    for (const password_manager::CredentialFacet& facet : entry.facets) {
      blocked_realms.insert(facet.signon_realm);
    }
  }
  std::vector<LoginCandidates> groups;
  groups.reserve(pending_groups_.size());
  for (LoginCandidates& group : pending_groups_) {
    if (blocked_realms.contains(group.front().signon_realm)) {
      ++summary_.blocked_in_target;
      continue;
    }
    groups.push_back(std::move(group));
  }
  pending_groups_.clear();
  if (groups.empty()) {
    Finish(Outcome::kNothingToImport);
    return;
  }

  decrypt_started_ = true;
  if (keychain_check_started_callback_) {
    std::move(keychain_check_started_callback_).Run();
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::USER_BLOCKING,
       base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&ChromiumPasswordImportSession::DecryptOnWorker,
                     std::move(key_reader_), cancelled_, std::move(groups)),
      base::BindOnce(&ChromiumPasswordImportSession::OnDecrypted,
                     weak_ptr_factory_.GetWeakPtr()));
}

void ChromiumPasswordImportSession::OnDecrypted(DecryptResult result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (finished_ || result.cancelled) {
    return;
  }
  if (keychain_check_finished_callback_) {
    std::move(keychain_check_finished_callback_).Run();
    // The owner may have cancelled from inside the callback.
    if (finished_) {
      return;
    }
  }
  if (result.key_error) {
    summary_.offer_csv_fallback = true;
    Finish(OutcomeForKeyStatus(*result.key_error));
    return;
  }
  summary_.undecryptable = result.undecryptable;
  if (result.wrong_key) {
    summary_.offer_csv_fallback = true;
    Finish(Outcome::kSkippedWrongKey);
    return;
  }
  if (!importer_) {
    return;
  }
  importer_->Import(
      result.passwords, password_manager::PasswordForm::Store::kProfileStore,
      base::BindOnce(&ChromiumPasswordImportSession::OnImportResults,
                     weak_ptr_factory_.GetWeakPtr()));
  // PasswordImporter keeps its own copy until it is done; ours is zeroed by
  // ~DecryptResult.
}

void ChromiumPasswordImportSession::OnImportResults(
    const password_manager::ImportResults& results) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  switch (results.status) {
    case password_manager::ImportResults::CONFLICTS: {
      summary_.conflicts.clear();
      summary_.conflicts.reserve(results.displayed_entries.size());
      for (const password_manager::ImportEntry& entry :
           results.displayed_entries) {
        // The password is not copied.
        summary_.conflicts.push_back(
            {.id = entry.id, .url = entry.url, .username = entry.username});
      }
      awaiting_conflicts_ = true;
      if (callback_) {
        Summary conflicts = summary_;
        conflicts.outcome = Outcome::kConflicts;
        callback_.Run(conflicts);
      }
      return;
    }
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
  pending_groups_.clear();
  summary_.outcome = outcome;
  if (callback_) {
    callback_.Run(summary_);
  }
}
