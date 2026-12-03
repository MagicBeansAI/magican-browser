// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_RUN_H_
#define CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_RUN_H_

#include <stddef.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/observer_list.h"
#include "base/observer_list_types.h"
#include "base/scoped_multi_source_observation.h"
#include "base/timer/timer.h"
#include "base/types/pass_key.h"
#include "base/values.h"
#include "chrome/browser/importer/chromium_password_import_session.h"
#include "chrome/browser/importer/importer_progress_observer.h"
#include "chrome/browser/magican/import/import_plan.h"
#include "chrome/browser/magican/import/import_types.h"
#include "chrome/browser/profiles/profile_observer.h"

class ChromiumSafeStorageKeyCache;
class ExternalProcessImporterHost;
class Profile;
class ScopedProfileKeepAlive;

namespace magican {
class ImportPageHandler;
}  // namespace magican

namespace magican::browser_import {

class ImportRunRegistry;
class SafariZipImportClient;

// One import started from magican://import (design sections 3 and 5,
// appendix A.5): creates the plan's new profiles first, then runs one
// ExternalProcessImporterHost per (source profile, target profile), in plan
// order, and reports every row change as an `import-progress` event and the
// end as one `import-finished`.
//
// Passwords: only a run built with the page handler's consent pass key (the
// user clicked Continue on the consent step, verified as a real gesture on
// the page's top-level frame) creates ChromiumPasswordImportSession. All of
// the import's sessions share one ChromiumSafeStorageKeyCache, so a browser's
// key is read once for the whole import. A session lives here, not in the
// import host: it may still decrypt after its host has moved on, and it
// holds conflicts until the user resolves them.
//
// Conflicts outlive the page document (A.4 import_get_session), but not the
// page: when the last import page closes, after a timeout, or when another
// import replaces this one, they are resolved keeping every saved password
// (the other passwords of that run are then written). Cancel destroys the
// sessions instead, so their plaintext is freed and nothing more is written.
//
// Lives on the UI thread, owned by ImportRunRegistry.
class ImportRun : public importer::ImporterProgressObserver,
                  public ProfileObserver {
 public:
  using ConsentKey = base::PassKey<ImportPageHandler>;
  // The resolve answer: the password row, or nullopt if it could not finish.
  using ResolveCallback =
      base::OnceCallback<void(std::optional<base::DictValue> row)>;

  // How long conflicts may wait for the user before the saved passwords are
  // kept for all of them.
  static constexpr base::TimeDelta kConflictTimeout = base::Minutes(30);

  // `password_consent` is set only when the user consented on the page;
  // without it no password session is created and no keychain is read, and
  // every password row ends `skipped` / `user_skipped`.
  ImportRun(ImportPlan plan,
            Profile* page_profile,
            std::optional<ConsentKey> password_consent,
            ImportRunRegistry* registry);
  ImportRun(const ImportRun&) = delete;
  ImportRun& operator=(const ImportRun&) = delete;
  ~ImportRun() override;

  // Begins the work in a later task, so the start answer reaches the page
  // before the first event (A.4).
  void Start();

  const std::string& import_id() const { return import_id_; }
  // The profile of the page that started this import. Only import pages of
  // this profile see its events, snapshot and conflicts, and may cancel or
  // resolve it: conflicts name sites and usernames of that profile.
  const base::FilePath& owner_profile_path() const {
    return owner_profile_path_;
  }
  // Still importing (not finished).
  bool IsRunning() const { return !finished_; }
  // Finished, with conflicts waiting for the user.
  bool HasPendingConflicts() const;
  // Finished, nothing waits, no session alive: the registry may forget it.
  bool IsIdle() const;

  base::ListValue RowsValue() const;
  // SessionSnapshot (A.3).
  base::DictValue Snapshot() const;

  // import_cancel. While running: stops the current host, destroys the
  // password sessions, cancels the rows still pending; `import-finished`
  // follows in a later task. After the end: discards the conflicts waiting
  // (those sessions write nothing).
  void Cancel();

  enum class ResolveError { kUnknownRun, kBadIds };
  // import_resolve_password_conflicts: `selected_ids` replace the saved
  // password, the other conflicts keep it. `callback` gets the run's
  // password row once its session has finished. Returns an error without
  // calling `callback` when `run_id` has no conflicts waiting or an id was
  // not offered.
  std::optional<ResolveError> ResolveConflicts(const std::string& run_id,
                                               const std::vector<int>& ids,
                                               ResolveCallback callback);

  // Resolves every waiting conflict keeping the saved passwords.
  void ResolveAllConflictsKeepingSaved();

 private:
  struct Target {
    Target();
    Target(Target&&);
    Target& operator=(Target&&);
    ~Target();

    TargetKind kind = TargetKind::kCurrent;
    base::FilePath path;
    std::string new_name;
    raw_ptr<Profile> profile = nullptr;
    std::unique_ptr<ScopedProfileKeepAlive> keep_alive;
    bool failed = false;
  };

  struct Run {
    Run();
    Run(Run&&);
    Run& operator=(Run&&);
    ~Run();

    size_t target = 0;
    // Indexes into `rows_`, by item.
    std::vector<size_t> rows;
    std::unique_ptr<ChromiumPasswordImportSession> session;
    std::unique_ptr<SafariZipImportClient> safari_zip;
    std::vector<ChromiumPasswordImportSession::ConflictEntry> conflicts;
    ResolveCallback resolve_callback;
    // Errors the import process reported, until the item ends (bitmask
    // and per-item value).
    uint16_t failed_items = 0;
    std::vector<std::pair<uint16_t, ItemError>> item_errors;
    bool started = false;
    bool ended = false;
  };

  // importer::ImporterProgressObserver (the current host):
  void ImportStarted() override;
  void ImportItemStarted(user_data_importer::ImportItem item) override;
  void ImportItemEnded(user_data_importer::ImportItem item) override;
  void ImportItemFailed(user_data_importer::ImportItem item,
                        importer::ImportItemError error) override;
  void ImportEnded() override;

  // ProfileObserver:
  void OnProfileWillBeDestroyed(Profile* profile) override;

  void ResolveTarget(size_t index);
  void OnTargetProfile(size_t index, Profile* profile);
  void StartNextRun();
  void StartRun(size_t index);
  void OnZipItem(size_t run,
                 user_data_importer::ImportItem item,
                 std::optional<size_t> count,
                 std::optional<ItemError> error);
  void OnZipPasswords(size_t run,
                      const ChromiumPasswordImportSession::Summary& summary);
  void AdvanceZipIfReady(size_t run);
  void OnKeychainCheck(size_t run, bool started);
  void OnPasswordSummary(size_t run,
                         const ChromiumPasswordImportSession::Summary& summary);
  void DestroySessionSoon(size_t run);
  void DoCancel();
  // Ends each open row as cancelled (or failed if an error was given).
  // Preserves rows whose conflict choices remain available.
  void EndOpenRows(size_t run, std::optional<ItemError> error);
  void FailRunsOfTarget(size_t target, ItemError error);
  void MaybeFinish();
  void SetRow(size_t row, RowState state, std::optional<ItemError> error);
  void SendProgress(size_t row);
  void SendEvent(std::string_view name, base::DictValue payload);
  std::optional<size_t> RowIndexFor(size_t run,
                                    user_data_importer::ImportItem item) const;
  base::DictValue SummaryValue() const;

  const std::string import_id_;
  const ImportPlan plan_;
  const base::WeakPtr<Profile> page_profile_;
  const base::FilePath owner_profile_path_;
  const std::optional<ConsentKey> password_consent_;
  const raw_ptr<ImportRunRegistry> registry_;
  // One per import: each browser's Safe Storage key is read once.
  const scoped_refptr<ChromiumSafeStorageKeyCache> key_cache_;

  std::vector<Target> targets_;
  std::vector<Run> runs_;
  std::vector<ProgressRow> rows_;
  // The host of `current_run_`; it deletes itself after ImportEnded().
  raw_ptr<ExternalProcessImporterHost> host_ = nullptr;
  std::optional<size_t> current_run_;
  size_t next_run_ = 0;
  bool started_ = false;
  bool targets_ready_ = false;
  bool cancelling_ = false;
  bool finished_ = false;
  // An import process died or could not start (outcome `failed`).
  bool failed_ = false;
  // Fixed when `import-finished` is sent.
  bool outcome_cancelled_ = false;
  int seq_ = 0;
  base::OneShotTimer conflict_timer_;
  base::ScopedMultiSourceObservation<Profile, ProfileObserver>
      profile_observations_{this};
  base::WeakPtrFactory<ImportRun> weak_factory_{this};
};

// The browser's imports from magican://import: at most one running at a time,
// from any page or profile (A.4 `busy`), plus the finished one whose
// conflicts wait, and finished ones still writing passwords after being
// replaced. Fans events out to every open import page (A.5).
class ImportRunRegistry {
 public:
  class Page : public base::CheckedObserver {
   public:
    // The profile this page belongs to.
    virtual const base::FilePath& GetPageProfilePath() const = 0;
    // An event of an import started from a page of this page's profile.
    virtual void OnImportEvent(std::string_view name,
                               const base::DictValue& payload) = 0;
  };

  static ImportRunRegistry& Get();

  ImportRunRegistry();
  ImportRunRegistry(const ImportRunRegistry&) = delete;
  ImportRunRegistry& operator=(const ImportRunRegistry&) = delete;
  ~ImportRunRegistry();

  void AddPage(Page* page);
  // When the last page of the current import's profile goes, its waiting
  // conflicts are resolved keeping the saved passwords.
  void RemovePage(Page* page);
  // An import page of `profile_path` is open.
  bool HasPagesFor(const base::FilePath& profile_path);

  // A run is importing.
  bool IsBusy() const;
  base::ScopedClosureRunner ReserveCsv();
  // The running import, or the finished one whose conflicts wait.
  ImportRun* current() { return current_.get(); }

  // Makes `run` the current import and starts it. A finished import with
  // waiting conflicts is resolved keeping the saved passwords and kept until
  // its sessions are done. Must not be called while IsBusy().
  ImportRun* StartRun(std::unique_ptr<ImportRun> run);

  // From ImportRun: `run`'s event to the pages of its profile.
  void Dispatch(const ImportRun& run,
                std::string_view name,
                const base::DictValue& payload);
  void OnRunMaybeIdle(ImportRun* run);

 private:
  void DeleteIdleRuns();

  bool csv_busy_ = false;
  std::unique_ptr<ImportRun> current_;
  std::vector<std::unique_ptr<ImportRun>> retired_;
  base::ObserverList<Page> pages_;
  base::WeakPtrFactory<ImportRunRegistry> weak_factory_{this};
};

}  // namespace magican::browser_import

#endif  // CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_RUN_H_
