// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_IMPORTER_CHROMIUM_PASSWORD_IMPORT_SESSION_H_
#define CHROME_BROWSER_IMPORTER_CHROMIUM_PASSWORD_IMPORT_SESSION_H_

#include <stddef.h>

#include <atomic>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/types/expected.h"
#include "base/types/pass_key.h"
#include "chrome/browser/importer/chromium_password_decryptor.h"
#include "chrome/common/importer/imported_encrypted_login.h"
#include "components/password_manager/core/browser/import/csv_password.h"
#include "components/password_manager/core/browser/import/import_results.h"

class ChromiumSafeStorageKeyCache;
class Profile;

namespace magican {
// The magican://import page handler (slice 9). The only class that may start
// a password import, after its user-gesture and consent checks.
class ImportPageHandler;
}  // namespace magican

namespace password_manager {
class PasswordImporter;
class SavedPasswordsPresenter;
}  // namespace password_manager

namespace user_data_importer {
struct SourceProfile;
}  // namespace user_data_importer

// Imports one Chromium-family source profile's saved passwords into one target
// profile, in the browser process, after the user agreed to it (design
// sections 2 and 7):
//
// 1. The import process sends the encrypted login rows (OnEncryptedLogins()).
//    "Never save" rows and rows that are not plain website logins are counted
//    and skipped. Rows for the same site and username collapse to the newest
//    one, so the conflict picker never shows two identical-looking entries.
// 2. Once the target's saved passwords are loaded, rows for sites the target
//    profile was told never to save are skipped too. With nothing left, it
//    stops here: no keychain prompt.
// 3. On a worker thread, the source browser's Safe Storage key is read (once
//    per browser for the whole run, ChromiumSafeStorageKeyCache), every row is
//    decrypted, and the key copy is destroyed (zeroed) before the task
//    returns. The key never reaches the import process. If more than a few
//    rows fail to decrypt, the key is taken to be wrong and nothing is
//    imported: a wrong key must never turn into garbage passwords.
// 4. The plaintext goes to PasswordImporter, which skips identical saved
//    passwords and hands conflicts (same site and username, different
//    password) back for the user to resolve. ProfileWriter::AddPasswordForm()
//    is never used: it would overwrite saved passwords silently.
//
// Every keychain outcome other than success (denied, locked, no key, error)
// and a wrong key end with a "skipped" outcome and offer_csv_fallback; the
// rest of the import is unaffected. Summaries carry counts and, for conflicts,
// site and username only: never a password.
//
// A session is bound to one (source browser, source profile, target profile)
// and is used for one import: ExternalProcessImporterHost reads passwords only
// for the run it is bound to, and checks again right before launching.
//
// Lives on the UI sequence. The owner keeps it alive until the final summary
// (after ResolveConflicts() when there were conflicts). While conflicts wait,
// PasswordImporter holds the plaintext rows and nothing is written; the owner
// resolves (an empty selection keeps every saved password) or destroys the
// session on page close, cancel or timeout. Cancel() (also sent by the import
// host when the import is cancelled or the import process dies) stops pending
// work, including a keychain read that has not started yet.
class ChromiumPasswordImportSession {
 public:
  enum class Outcome {
    // Every importable row was imported or was already saved.
    kImported,
    // Waiting for the user: call ResolveConflicts().
    kConflicts,
    // The source had nothing to import (no logins, or only skipped rows).
    kNothingToImport,
    // The login database could not be read ("quit X and import again").
    kSourceUnreadable,
    // Keychain outcomes: passwords skipped, CSV fallback offered.
    kSkippedKeychainDenied,
    kSkippedNoKey,
    kSkippedKeychainLocked,
    kSkippedKeychainError,
    // The key did not decrypt the rows: nothing imported, CSV offered.
    kSkippedWrongKey,
    // PasswordImporter failed.
    kImportFailed,
    // Cancel() was called, or the import ended abnormally.
    kCancelled,
  };

  // One conflicting credential: site and username only, by construction.
  struct ConflictEntry {
    // Pass back to ResolveConflicts() to replace the saved password.
    int id = 0;
    std::string url;
    std::string username;
  };

  struct Summary {
    Summary();
    Summary(const Summary&);
    Summary& operator=(const Summary&);
    ~Summary();

    Outcome outcome = Outcome::kNothingToImport;
    // Rows the import process sent.
    size_t rows_read = 0;
    // "Never save" rows in the source: counted, never imported.
    size_t blocklisted_skipped = 0;
    // Rows for sites the target profile is set never to save passwords for.
    size_t blocked_in_target = 0;
    // HTTP auth, federated and other non-form rows.
    size_t unsupported_skipped = 0;
    // Rows the key could not decrypt.
    size_t undecryptable = 0;
    // Older rows for a site and username that the source has more than once
    // (for example in both login databases); the newest row was kept.
    size_t duplicates_in_source = 0;
    // Passwords added or updated.
    size_t imported = 0;
    // Rows PasswordImporter rejected (bad URL, too long, ...).
    size_t invalid_rows = 0;
    // For kConflicts.
    std::vector<ConflictEntry> conflicts;
    // True when the passwords CSV card should be offered instead.
    bool offer_csv_fallback = false;
  };

  // Runs once with the first summary and again after ResolveConflicts().
  using SummaryCallback = base::RepeatingCallback<void(const Summary&)>;
  using KeyReader = importer::SafeStorageKeyReader;

  // More undecryptable rows than this (or than a tenth of the rows, if that
  // is larger) means the key is wrong.
  static constexpr size_t kMaxUndecryptableRows = 3;

  // The production entry point, for the magican://import handler only, after
  // the user's gesture and the consent step for `source`'s browser. Imports
  // into `target`'s profile password store. `key_cache` is shared by every
  // session of one import run (one keychain read per browser); null gives
  // this session its own.
  static std::unique_ptr<ChromiumPasswordImportSession> CreateAfterUserConsent(
      base::PassKey<magican::ImportPageHandler>,
      Profile* target,
      const user_data_importer::SourceProfile& source,
      scoped_refptr<ChromiumSafeStorageKeyCache> key_cache,
      SummaryCallback callback);

  // Tests: any presenter and key reader. `presenter` must not be initialized
  // yet; the session initializes it.
  static std::unique_ptr<ChromiumPasswordImportSession> CreateForTesting(
      std::unique_ptr<password_manager::SavedPasswordsPresenter> presenter,
      KeyReader key_reader,
      const user_data_importer::SourceProfile& source,
      const Profile* target,
      SummaryCallback callback);

  ChromiumPasswordImportSession(const ChromiumPasswordImportSession&) = delete;
  ChromiumPasswordImportSession& operator=(
      const ChromiumPasswordImportSession&) = delete;
  ~ChromiumPasswordImportSession();

  // True if this session may read passwords for importing `source` into
  // `target`: same browser, same source profile, same target profile, and not
  // used or cancelled yet.
  bool IsBoundTo(const user_data_importer::SourceProfile& source,
                 const Profile* target) const;

  // The import process's encrypted rows. Only the first call counts.
  void OnEncryptedLogins(const std::vector<ImportedEncryptedLogin>& logins);

  // The import process finished reading. Ends the session if no rows came,
  // as kSourceUnreadable when reading failed, else kNothingToImport.
  void OnSourceReadFinished(bool read_failed);

  // After kConflicts: replaces the saved passwords of the conflicts whose
  // ids are in `selected_ids`; the others keep the saved password.
  void ResolveConflicts(const std::vector<int>& selected_ids);

  // Stops everything still pending and reports kCancelled (unless the session
  // already finished). Also drops PasswordImporter, so plaintext it holds for
  // conflicts that were never resolved is freed; ResolveConflicts() then does
  // nothing.
  void Cancel();

  // `started` runs once, on the UI sequence, right before the worker task
  // that reads the Safe Storage key (and may make macOS show its prompt) is
  // posted; `finished` runs once when that task has answered, before the
  // outcome is worked out. Neither runs when the session ends without a
  // keychain read, and `finished` doesn't run after Cancel(). The key may
  // come from the run's ChromiumSafeStorageKeyCache, so a prompt is possible,
  // not certain.
  void set_keychain_check_callbacks(base::OnceClosure started,
                                    base::OnceClosure finished) {
    keychain_check_started_callback_ = std::move(started);
    keychain_check_finished_callback_ = std::move(finished);
  }

  base::WeakPtr<ChromiumPasswordImportSession> GetWeakPtr();

 private:
  struct DecryptResult;
  using CancelFlag = base::RefCountedData<std::atomic<bool>>;
  using LoginCandidates = std::vector<ImportedEncryptedLogin>;

  ChromiumPasswordImportSession(
      std::unique_ptr<password_manager::SavedPasswordsPresenter> presenter,
      KeyReader key_reader,
      const user_data_importer::SourceProfile& source,
      const Profile* target,
      SummaryCallback callback);

  // Worker thread: reads the key, decrypts one candidate per login and
  // destroys the key.
  static DecryptResult DecryptOnWorker(
      KeyReader key_reader,
      scoped_refptr<CancelFlag> cancelled,
      std::vector<LoginCandidates> groups);

  void OnPresenterReady();
  void MaybeStartDecrypt();
  void OnDecrypted(DecryptResult result);
  void OnImportResults(const password_manager::ImportResults& results);
  void Finish(Outcome outcome);

  const std::string browser_id_;
  const std::string profile_dir_;
  // Compared, never dereferenced.
  const raw_ptr<const Profile, DanglingUntriaged> target_profile_;

  std::unique_ptr<password_manager::SavedPasswordsPresenter> presenter_;
  std::unique_ptr<password_manager::PasswordImporter> importer_;
  KeyReader key_reader_;
  SummaryCallback callback_;
  base::OnceClosure keychain_check_started_callback_;
  base::OnceClosure keychain_check_finished_callback_;
  scoped_refptr<CancelFlag> cancelled_;

  bool presenter_ready_ = false;
  bool logins_received_ = false;
  bool decrypt_started_ = false;
  bool finished_ = false;
  bool awaiting_conflicts_ = false;
  // Filtered, still-encrypted candidates per login, waiting for the presenter.
  std::vector<LoginCandidates> pending_groups_;
  Summary summary_;

  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ChromiumPasswordImportSession> weak_ptr_factory_{this};
};

#endif  // CHROME_BROWSER_IMPORTER_CHROMIUM_PASSWORD_IMPORT_SESSION_H_
