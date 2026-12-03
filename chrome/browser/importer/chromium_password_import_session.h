// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_IMPORTER_CHROMIUM_PASSWORD_IMPORT_SESSION_H_
#define CHROME_BROWSER_IMPORTER_CHROMIUM_PASSWORD_IMPORT_SESSION_H_

#include <stddef.h>

#include <memory>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/types/expected.h"
#include "chrome/browser/importer/chromium_password_decryptor.h"
#include "components/password_manager/core/browser/import/csv_password.h"
#include "components/password_manager/core/browser/import/import_results.h"

class Profile;
struct ImportedEncryptedLogin;

namespace password_manager {
class PasswordImporter;
class SavedPasswordsPresenter;
}  // namespace password_manager

namespace user_data_importer {
struct SourceProfile;
}  // namespace user_data_importer

// Imports one Chromium-family source profile's saved passwords, in the browser
// process, after the user agreed to it (design sections 2 and 7):
//
// 1. The import process sends the encrypted login rows (OnEncryptedLogins()).
//    "Never save" rows and rows that are not plain website logins are counted
//    and skipped. With nothing left, it stops here: no keychain prompt.
// 2. On a worker thread, the source browser's Safe Storage key is read from
//    the keychain (macOS shows its prompt), every row is decrypted, and the
//    key is destroyed (zeroed) before the task returns. The key never leaves
//    that task and never reaches the import process.
// 3. The plaintext goes to PasswordImporter, which skips identical saved
//    passwords and hands conflicts (same site and username, different
//    password) back for the user to resolve. ProfileWriter::AddPasswordForm()
//    is never used: it would overwrite saved passwords silently.
//
// Every keychain outcome other than success (denied, locked, no key, error)
// ends with a "skipped" outcome and offer_csv_fallback, and the rest of the
// import is unaffected. Summaries carry counts and, for conflicts, site and
// username only: never a password, in memory handed out or in logs.
//
// Lives on the UI sequence. The owner keeps it alive until it has the final
// summary (after ResolveConflicts() when there were conflicts). If the import
// is cancelled before the rows arrive, no summary comes: the owner simply
// destroys the session, and with it any pending work.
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
    // The key was read but no row decrypted with it.
    kNothingDecrypted,
    // PasswordImporter failed.
    kImportFailed,
  };

  struct Summary {
    Summary();
    Summary(const Summary&);
    Summary& operator=(const Summary&);
    ~Summary();

    Outcome outcome = Outcome::kNothingToImport;
    // Rows the import process sent.
    size_t rows_read = 0;
    // "Never save" rows: counted, never imported.
    size_t blocklisted_skipped = 0;
    // HTTP auth, federated and other non-form rows.
    size_t unsupported_skipped = 0;
    // Rows the key could not decrypt.
    size_t undecryptable = 0;
    // Same site, username and password more than once in the source (for
    // example in both login databases).
    size_t duplicates_in_source = 0;
    // Passwords added or updated.
    size_t imported = 0;
    // Rows PasswordImporter rejected (bad URL, too long, ...).
    size_t invalid_rows = 0;
    // For kConflicts: one entry per conflicting credential, site and username
    // only; `password` is always empty. Pass the chosen `id`s to
    // ResolveConflicts().
    std::vector<password_manager::ImportEntry> conflicts;
    // True when the passwords CSV card should be offered instead.
    bool offer_csv_fallback = false;
  };

  // Runs once with the first summary and again after ResolveConflicts().
  using SummaryCallback = base::RepeatingCallback<void(const Summary&)>;

  // Reads the source browser's Safe Storage key. Runs on a worker thread and
  // may block on the macOS keychain prompt.
  using KeyReader = base::OnceCallback<
      base::expected<SafeStorageKey, SafeStorageKeyStatus>()>;

  // The production entry point. Call it only once the user agreed, on the
  // import page's consent step, to import passwords from `source`'s browser;
  // the session is what lets the keychain be read at all. Imports into
  // `target`'s profile password store.
  static std::unique_ptr<ChromiumPasswordImportSession> CreateAfterUserConsent(
      Profile* target,
      const user_data_importer::SourceProfile& source,
      SummaryCallback callback);

  // `presenter` must not be initialized yet; the session initializes it.
  ChromiumPasswordImportSession(
      std::unique_ptr<password_manager::SavedPasswordsPresenter> presenter,
      KeyReader key_reader,
      SummaryCallback callback);
  ChromiumPasswordImportSession(const ChromiumPasswordImportSession&) = delete;
  ChromiumPasswordImportSession& operator=(
      const ChromiumPasswordImportSession&) = delete;
  ~ChromiumPasswordImportSession();

  // The import process's encrypted rows. Only the first call counts.
  void OnEncryptedLogins(const std::vector<ImportedEncryptedLogin>& logins);

  // The import process finished reading. Ends the session if no rows came,
  // as kSourceUnreadable when reading failed, else kNothingToImport.
  void OnSourceReadFinished(bool read_failed);

  // After kConflicts: replaces the saved passwords of the conflicts whose
  // ids are in `selected_ids`; the others keep the saved password.
  void ResolveConflicts(const std::vector<int>& selected_ids);

  base::WeakPtr<ChromiumPasswordImportSession> GetWeakPtr();

 private:
  struct DecryptResult;

  // Worker thread: reads the key, decrypts `rows`, destroys the key.
  static DecryptResult DecryptOnWorker(
      KeyReader key_reader,
      std::vector<ImportedEncryptedLogin> rows);

  void OnPresenterReady();
  void OnDecrypted(DecryptResult result);
  void MaybeStartImport();
  void OnImportResults(const password_manager::ImportResults& results);
  void Finish(Outcome outcome);

  std::unique_ptr<password_manager::SavedPasswordsPresenter> presenter_;
  std::unique_ptr<password_manager::PasswordImporter> importer_;
  KeyReader key_reader_;
  SummaryCallback callback_;

  bool presenter_ready_ = false;
  bool logins_received_ = false;
  bool finished_ = false;
  bool awaiting_conflicts_ = false;
  // Decrypted rows waiting for the presenter; cleared as soon as they are
  // handed to PasswordImporter.
  std::vector<password_manager::CSVPassword> pending_passwords_;
  Summary summary_;

  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ChromiumPasswordImportSession> weak_ptr_factory_{this};
};

#endif  // CHROME_BROWSER_IMPORTER_CHROMIUM_PASSWORD_IMPORT_SESSION_H_
