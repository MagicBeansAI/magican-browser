// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/import/import_run.h"

#include <algorithm>
#include <utility>

#include "base/check.h"
#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/uuid.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/importer/chromium_import_ledger.h"
#include "chrome/browser/importer/chromium_safe_storage_key_cache.h"
#include "chrome/browser/importer/external_process_importer_host.h"
#include "chrome/browser/importer/profile_writer.h"
#include "chrome/browser/magican/import/safari_zip_import_client.h"
#include "chrome/browser/profiles/keep_alive/profile_keep_alive_types.h"
#include "chrome/browser/profiles/keep_alive/scoped_profile_keep_alive.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_avatar_icon_util.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "components/prefs/pref_service.h"

namespace magican::browser_import {

namespace {

using user_data_importer::ImportItem;
using Outcome = ChromiumPasswordImportSession::Outcome;

void PostToSelf(base::OnceClosure task) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
                                                           std::move(task));
}

}  // namespace

ImportRun::Target::Target() = default;
ImportRun::Target::Target(Target&&) = default;
ImportRun::Target& ImportRun::Target::operator=(Target&&) = default;
ImportRun::Target::~Target() = default;

ImportRun::Run::Run() = default;
ImportRun::Run::Run(Run&&) = default;
ImportRun::Run& ImportRun::Run::operator=(Run&&) = default;
ImportRun::Run::~Run() = default;

ImportRun::ImportRun(ImportPlan plan,
                     Profile* page_profile,
                     std::optional<ConsentKey> password_consent,
                     ImportRunRegistry* registry)
    : import_id_(base::Uuid::GenerateRandomV4().AsLowercaseString()),
      plan_(std::move(plan)),
      page_profile_(page_profile ? page_profile->GetWeakPtr()
                                 : base::WeakPtr<Profile>()),
      owner_profile_path_(page_profile ? page_profile->GetPath()
                                       : base::FilePath()),
      password_consent_(std::move(password_consent)),
      registry_(registry),
      key_cache_(base::MakeRefCounted<ChromiumSafeStorageKeyCache>()) {
  CHECK(registry_);
  // One target per Magican profile: several source profiles may merge into
  // one (design section 3). New profiles with the same name are one profile.
  for (const PlannedRun& planned : plan_.runs) {
    std::optional<size_t> target;
    for (size_t i = 0; i < targets_.size(); ++i) {
      const Target& candidate = targets_[i];
      if (candidate.kind != planned.target_kind) {
        continue;
      }
      if ((planned.target_kind == TargetKind::kNew &&
           candidate.new_name == planned.target_name) ||
          (planned.target_kind != TargetKind::kNew &&
           candidate.path == planned.target_path)) {
        target = i;
        break;
      }
    }
    if (!target) {
      Target added;
      added.kind = planned.target_kind;
      added.path = planned.target_path;
      if (planned.target_kind == TargetKind::kNew) {
        added.new_name = planned.target_name;
      }
      targets_.push_back(std::move(added));
      target = targets_.size() - 1;
    }

    Run run;
    run.target = *target;
    // Rows in run order, then item display order (A.5).
    for (ImportItem item : SupportedItems()) {
      if (planned.items & item) {
        run.rows.push_back(rows_.size());
        rows_.push_back({.run_id = planned.run_id, .item = item});
      }
    }
    runs_.push_back(std::move(run));
  }
}

ImportRun::~ImportRun() {
  // Nothing below may call back into this half-destroyed run: a host's
  // Cancel() cancels its password session, whose summary callback is bound
  // to a weak pointer.
  weak_factory_.InvalidateWeakPtrs();
  conflict_timer_.Stop();
  if (host_) {
    // Only reached at teardown; the host deletes itself.
    host_->set_observer(nullptr);
    std::exchange(host_, nullptr)->Cancel();
  }
  // Sessions are destroyed with `runs_`: a pending keychain read is
  // abandoned and decrypted rows are zeroed.
}

void ImportRun::Start() {
  CHECK(!started_);
  started_ = true;
  PostToSelf(
      base::BindOnce(&ImportRun::ResolveTarget, weak_factory_.GetWeakPtr(), 0));
}

bool ImportRun::HasPendingConflicts() const {
  for (const Run& run : runs_) {
    if (!run.conflicts.empty()) {
      return true;
    }
  }
  return false;
}

bool ImportRun::IsIdle() const {
  if (!finished_) {
    return false;
  }
  for (const Run& run : runs_) {
    if (run.session || run.safari_zip) {
      return false;
    }
  }
  return true;
}

base::ListValue ImportRun::RowsValue() const {
  base::ListValue rows;
  for (const ProgressRow& row : rows_) {
    rows.Append(row.ToValue());
  }
  return rows;
}

base::DictValue ImportRun::Snapshot() const {
  base::DictValue snapshot;
  snapshot.Set("import_id", import_id_);
  snapshot.Set("plan", plan_.ToValue());
  snapshot.Set("rows", RowsValue());
  snapshot.Set("last_seq", seq_);
  if (finished_) {
    snapshot.Set("summary", SummaryValue());
  } else {
    snapshot.Set("summary", base::Value());
  }
  return snapshot;
}

// Targets ---------------------------------------------------------------------

void ImportRun::ResolveTarget(size_t index) {
  if (cancelling_ || finished_) {
    return;
  }
  if (index >= targets_.size()) {
    targets_ready_ = true;
    StartNextRun();
    return;
  }
  Target& target = targets_[index];
  ProfileManager* manager =
      g_browser_process ? g_browser_process->profile_manager() : nullptr;
  switch (target.kind) {
    case TargetKind::kCurrent:
      OnTargetProfile(index, page_profile_.get());
      return;
    case TargetKind::kExisting:
      if (!manager) {
        OnTargetProfile(index, nullptr);
        return;
      }
      if (Profile* loaded = manager->GetProfileByPath(target.path)) {
        OnTargetProfile(index, loaded);
        return;
      }
      if (!manager->LoadProfileByPath(
              target.path, /*incognito=*/false,
              base::BindOnce(&ImportRun::OnTargetProfile,
                             weak_factory_.GetWeakPtr(), index))) {
        OnTargetProfile(index, nullptr);
      }
      return;
    case TargetKind::kNew:
      if (!manager) {
        OnTargetProfile(index, nullptr);
        return;
      }
      // Never signed in, never syncing: a plain local profile (design
      // section 3).
      ProfileManager::CreateMultiProfileAsync(
          base::UTF8ToUTF16(target.new_name),
          profiles::GetPlaceholderAvatarIndex(), /*is_hidden=*/false,
          base::BindOnce(&ImportRun::OnTargetProfile,
                         weak_factory_.GetWeakPtr(), index));
      return;
    case TargetKind::kSkip:
      break;
  }
  OnTargetProfile(index, nullptr);
}

void ImportRun::OnTargetProfile(size_t index, Profile* profile) {
  if (cancelling_ || finished_ || index >= targets_.size()) {
    return;
  }
  Target& target = targets_[index];
  if (profile && profile->IsRegularProfile() && !profile->IsOffTheRecord()) {
    target.keep_alive = ScopedProfileKeepAlive::TryAcquire(
        profile, ProfileKeepAliveOrigin::kMagicanImport);
  }
  if (target.keep_alive) {
    target.profile = profile;
    if (!profile_observations_.IsObservingSource(profile)) {
      profile_observations_.AddObservation(profile);
    }
  } else {
    target.failed = true;
    FailRunsOfTarget(index, target.kind == TargetKind::kNew
                                ? ItemError::kProfileCreateFailed
                                : ItemError::kInternal);
  }
  // Next target in a new task: profile loads may answer synchronously.
  PostToSelf(base::BindOnce(&ImportRun::ResolveTarget,
                            weak_factory_.GetWeakPtr(), index + 1));
}

void ImportRun::FailRunsOfTarget(size_t target, ItemError error) {
  for (size_t i = 0; i < runs_.size(); ++i) {
    if (runs_[i].target == target && !runs_[i].started) {
      runs_[i].ended = true;
      EndOpenRows(i, error);
    }
  }
}

// Runs ------------------------------------------------------------------------

void ImportRun::StartNextRun() {
  if (cancelling_ || finished_ || host_) {
    return;
  }
  while (next_run_ < runs_.size()) {
    const size_t index = next_run_++;
    if (runs_[index].ended) {
      continue;
    }
    StartRun(index);
    return;
  }
  MaybeFinish();
}

void ImportRun::StartRun(size_t index) {
  const PlannedRun& planned = plan_.runs[index];
  Run& run = runs_[index];
  Profile* profile = targets_[run.target].profile;
  if (!profile) {
    run.ended = true;
    EndOpenRows(index, ItemError::kInternal);
    PostToSelf(
        base::BindOnce(&ImportRun::StartNextRun, weak_factory_.GetWeakPtr()));
    return;
  }

  uint16_t items = planned.items;
  if (items & user_data_importer::PASSWORDS) {
    if (password_consent_ &&
        planned.source.importer_type == user_data_importer::TYPE_CHROMIUM) {
      // The user consented on the page (a verified click on its top-level
      // frame): only now may a session that reads the keychain exist.
      run.session = ChromiumPasswordImportSession::CreateAfterUserConsent(
          *password_consent_, profile, planned.source, key_cache_,
          base::BindRepeating(&ImportRun::OnPasswordSummary,
                              weak_factory_.GetWeakPtr(), index));
      run.session->set_keychain_check_callbacks(
          base::BindOnce(&ImportRun::OnKeychainCheck,
                         weak_factory_.GetWeakPtr(), index, /*started=*/true),
          base::BindOnce(&ImportRun::OnKeychainCheck,
                         weak_factory_.GetWeakPtr(), index,
                         /*started=*/false));
    } else if (!password_consent_) {
      // "Skip passwords": no session, no keychain, the login databases are
      // not even copied.
      items &= ~user_data_importer::PASSWORDS;
      if (std::optional<size_t> row =
              RowIndexFor(index, user_data_importer::PASSWORDS)) {
        SetRow(*row, RowState::kSkipped, ItemError::kUserSkipped);
        SendProgress(*row);
      }
    }
  }
  run.started = true;
  if (items == user_data_importer::NONE) {
    run.ended = true;
    PostToSelf(
        base::BindOnce(&ImportRun::StartNextRun, weak_factory_.GetWeakPtr()));
    return;
  }

  current_run_ = index;
  if (planned.source.browser_id == "safari-zip") {
    for (ImportItem item : SupportedItems()) {
      if (items & item) {
        ImportItemStarted(item);
      }
    }
    run.safari_zip = std::make_unique<SafariZipImportClient>(
        profile, planned.source.source_path, items,
        base::BindRepeating(&ImportRun::OnZipItem, weak_factory_.GetWeakPtr(),
                            index),
        base::BindRepeating(&ImportRun::OnZipPasswords,
                            weak_factory_.GetWeakPtr(), index));
    run.safari_zip->Start();
    return;
  }
  auto* host = new ExternalProcessImporterHost();
  host_ = host;
  host->set_headless();
  host->set_observer(this);
  if (run.session) {
    host->set_chromium_password_import_session(run.session->GetWeakPtr());
  }
  // May end synchronously (ImportEnded() clears `host_`); `host` is not used
  // after this call.
  host->StartImportSettings(planned.source, profile, items,
                            new ProfileWriter(profile));
}

void ImportRun::OnZipItem(size_t run,
                          ImportItem item,
                          std::optional<size_t> count,
                          std::optional<ItemError> error) {
  const auto row = RowIndexFor(run, item);
  if (!row || rows_[*row].IsTerminal()) {
    return;
  }
  SetRow(*row, error ? RowState::kFailed : RowState::kDone, error);
  if (count) {
    rows_[*row].counts.emplace().imported = *count;
  }
  failed_ |= error.has_value();
  SendProgress(*row);
  AdvanceZipIfReady(run);
}

void ImportRun::OnZipPasswords(
    size_t run,
    const ChromiumPasswordImportSession::Summary& summary) {
  failed_ |= summary.outcome == Outcome::kImportFailed;
  OnPasswordSummary(run, summary);
  AdvanceZipIfReady(run);
}

void ImportRun::AdvanceZipIfReady(size_t index) {
  Run& run = runs_[index];
  for (size_t index_in_rows : run.rows) {
    const ProgressRow& row = rows_[index_in_rows];
    if (!row.IsTerminal() && row.state != RowState::kNeedsChoice) {
      return;
    }
  }
  if (!run.ended) {
    run.ended = true;
    current_run_.reset();
    if (run.conflicts.empty() && !run.resolve_callback) {
      DestroySessionSoon(index);
    }
    PostToSelf(
        base::BindOnce(&ImportRun::StartNextRun, weak_factory_.GetWeakPtr()));
  }
}

void ImportRun::ImportStarted() {}

void ImportRun::ImportItemStarted(ImportItem item) {
  if (!current_run_) {
    return;
  }
  std::optional<size_t> row = RowIndexFor(*current_run_, item);
  if (row && rows_[*row].state == RowState::kPending) {
    SetRow(*row, RowState::kActive, std::nullopt);
    SendProgress(*row);
  }
}

void ImportRun::ImportItemFailed(ImportItem item,
                                 importer::ImportItemError error) {
  if (!current_run_) {
    return;
  }
  Run& run = runs_[*current_run_];
  if (!(run.failed_items & item)) {
    run.failed_items |= item;
    run.item_errors.emplace_back(item, ItemErrorFromImporter(error));
  }
}

void ImportRun::ImportItemEnded(ImportItem item) {
  if (!current_run_) {
    return;
  }
  std::optional<size_t> row = RowIndexFor(*current_run_, item);
  if (!row || rows_[*row].IsTerminal() ||
      rows_[*row].state == RowState::kNeedsChoice) {
    return;
  }
  // The password row ends with its session's outcome: the rows are only
  // read here, then decrypted and imported in the browser.
  if (item == user_data_importer::PASSWORDS) {
    return;
  }
  const Run& run = runs_[*current_run_];
  if (run.failed_items & item) {
    ItemError error = ItemError::kSourceUnreadable;
    for (const auto& [bit, value] : run.item_errors) {
      if (bit == item) {
        error = value;
      }
    }
    SetRow(*row, RowState::kFailed, error);
  } else {
    SetRow(*row, RowState::kDone, std::nullopt);
  }
  SendProgress(*row);
}

void ImportRun::ImportEnded() {
  // The host deletes itself when this returns.
  host_ = nullptr;
  if (!current_run_) {
    return;
  }
  const size_t index = *std::exchange(current_run_, std::nullopt);
  Run& run = runs_[index];
  run.ended = true;

  for (size_t row_index : run.rows) {
    ProgressRow& row = rows_[row_index];
    if (row.IsTerminal() || row.state == RowState::kNeedsChoice) {
      continue;
    }
    if (row.item == user_data_importer::PASSWORDS) {
      // Never reported by the import process although requested: the
      // session gets nothing and must not wait.
      if (run.session && row.state == RowState::kPending) {
        if (!cancelling_) {
          failed_ = true;
        }
        run.session->Cancel();
      }
      continue;
    }
    if (cancelling_) {
      SetRow(row_index, RowState::kCancelled, std::nullopt);
    } else {
      // The import process died, or never got to this item.
      failed_ = true;
      SetRow(row_index, RowState::kFailed, ItemError::kInternal);
    }
    SendProgress(row_index);
  }

  if (!cancelling_) {
    PostToSelf(
        base::BindOnce(&ImportRun::StartNextRun, weak_factory_.GetWeakPtr()));
  }
}

// Passwords -------------------------------------------------------------------

void ImportRun::OnKeychainCheck(size_t run, bool started) {
  std::optional<size_t> row = RowIndexFor(run, user_data_importer::PASSWORDS);
  if (!row || rows_[*row].IsTerminal()) {
    return;
  }
  // checking_keychain while the key is read, then back to active while the
  // rows are decrypted and imported (A.5).
  if (started || rows_[*row].state == RowState::kCheckingKeychain) {
    SetRow(*row, started ? RowState::kCheckingKeychain : RowState::kActive,
           std::nullopt);
    SendProgress(*row);
  }
}

void ImportRun::OnPasswordSummary(
    size_t run_index,
    const ChromiumPasswordImportSession::Summary& summary) {
  std::optional<size_t> row_index =
      RowIndexFor(run_index, user_data_importer::PASSWORDS);
  if (!row_index) {
    return;
  }
  Run& run = runs_[run_index];
  ProgressRow& row = rows_[*row_index];

  if (summary.outcome == Outcome::kConflicts) {
    run.conflicts = summary.conflicts;
    ApplyPasswordSummary(summary, row);
    SendProgress(*row_index);
    if (!conflict_timer_.IsRunning()) {
      conflict_timer_.Start(
          FROM_HERE, kConflictTimeout,
          base::BindOnce(&ImportRun::ResolveAllConflictsKeepingSaved,
                         weak_factory_.GetWeakPtr()));
    }
    if (!registry_->HasPagesFor(owner_profile_path_)) {
      // Nobody can choose: keep every saved password.
      PostToSelf(base::BindOnce(&ImportRun::ResolveAllConflictsKeepingSaved,
                                weak_factory_.GetWeakPtr()));
    }
    MaybeFinish();
    return;
  }

  run.conflicts.clear();
  ApplyPasswordSummary(summary, row);
  if (finished_ && row.state == RowState::kDone && page_profile_) {
    page_profile_->GetPrefs()->SetBoolean(importer::kBrowserImportCompletedPref,
                                          true);
  }
  if (summary.outcome == Outcome::kCancelled && !cancelling_) {
    // Not the user's cancel: the import process died or never sent the
    // logins.
    failed_ = true;
    row.state = RowState::kFailed;
    row.error = ItemError::kInternal;
  }
  if (run.resolve_callback) {
    // The resolve answer carries the row; no event follows it (A.4).
    std::move(run.resolve_callback).Run(row.ToValue());
  } else {
    SendProgress(*row_index);
  }
  // Called from inside the session: destroy it later.
  if (!run.safari_zip || run.ended) {
    DestroySessionSoon(run_index);
  }
  MaybeFinish();
}

void ImportRun::DestroySessionSoon(size_t run) {
  PostToSelf(base::BindOnce(
      [](base::WeakPtr<ImportRun> self, size_t run) {
        if (!self) {
          return;
        }
        self->runs_[run].session.reset();
        self->runs_[run].safari_zip.reset();
        self->registry_->OnRunMaybeIdle(self.get());
      },
      weak_factory_.GetWeakPtr(), run));
}

std::optional<ImportRun::ResolveError> ImportRun::ResolveConflicts(
    const std::string& run_id,
    const std::vector<int>& ids,
    ResolveCallback callback) {
  std::optional<size_t> index;
  for (size_t i = 0; i < plan_.runs.size(); ++i) {
    if (plan_.runs[i].run_id == run_id) {
      index = i;
      break;
    }
  }
  if (!index) {
    return ResolveError::kUnknownRun;
  }
  Run& run = runs_[*index];
  if ((!run.session && !run.safari_zip) || run.conflicts.empty() ||
      run.resolve_callback) {
    return ResolveError::kUnknownRun;
  }
  for (int id : ids) {
    bool offered = false;
    for (const ChromiumPasswordImportSession::ConflictEntry& conflict :
         run.conflicts) {
      offered |= conflict.id == id;
    }
    if (!offered) {
      return ResolveError::kBadIds;
    }
  }
  run.resolve_callback = std::move(callback);
  // Gone from snapshots from now on (A.4).
  run.conflicts.clear();
  if (!HasPendingConflicts()) {
    conflict_timer_.Stop();
  }
  if (run.safari_zip) {
    run.safari_zip->ResolveConflicts(ids);
  } else {
    run.session->ResolveConflicts(ids);
  }
  return std::nullopt;
}

void ImportRun::ResolveAllConflictsKeepingSaved() {
  conflict_timer_.Stop();
  for (Run& run : runs_) {
    if (run.conflicts.empty() || run.resolve_callback) {
      continue;
    }
    run.conflicts.clear();
    if (run.safari_zip) {
      run.safari_zip->ResolveConflicts({});
    } else if (run.session) {
      run.session->ResolveConflicts({});
    }
  }
}

// Cancel ----------------------------------------------------------------------

void ImportRun::Cancel() {
  if (cancelling_) {
    return;
  }
  cancelling_ = true;
  if (finished_) {
    // Discard the conflicts still waiting: those sessions write nothing and
    // free their plaintext now. No event: the import already finished.
    conflict_timer_.Stop();
    for (Run& run : runs_) {
      run.conflicts.clear();
      if (run.session) {
        run.session->Cancel();
      }
    }
    registry_->OnRunMaybeIdle(this);
    return;
  }
  // The cancel answer goes out first; `import-finished` follows (A.4).
  PostToSelf(base::BindOnce(&ImportRun::DoCancel, weak_factory_.GetWeakPtr()));
}

void ImportRun::DoCancel() {
  conflict_timer_.Stop();
  if (host_) {
    // Ends synchronously through ImportEnded(); it also cancels the current
    // run's password session.
    host_->Cancel();
  }
  for (size_t i = 0; i < runs_.size(); ++i) {
    Run& run = runs_[i];
    run.conflicts.clear();
    if (run.session) {
      // A session that has not reached the keychain never reads it, and
      // decrypted rows are freed.
      run.session->Cancel();
    }
    if (run.safari_zip) {
      run.safari_zip.reset();
      run.ended = true;
      if (const auto row = RowIndexFor(i, user_data_importer::PASSWORDS);
          row && rows_[*row].state == RowState::kNeedsChoice) {
        SetRow(*row, RowState::kCancelled, std::nullopt);
        SendProgress(*row);
      }
      if (run.resolve_callback) {
        std::move(run.resolve_callback).Run(std::nullopt);
      }
    }
    EndOpenRows(i, std::nullopt);
  }
  MaybeFinish();
}

void ImportRun::EndOpenRows(size_t run, std::optional<ItemError> error) {
  for (size_t row_index : runs_[run].rows) {
    const ProgressRow& row = rows_[row_index];
    if (row.IsTerminal() || (row.state == RowState::kNeedsChoice &&
                             !runs_[run].conflicts.empty())) {
      continue;
    }
    if (error) {
      SetRow(row_index, RowState::kFailed, error);
    } else {
      SetRow(row_index, RowState::kCancelled, std::nullopt);
    }
    SendProgress(row_index);
  }
}

// Profiles going away ---------------------------------------------------------

void ImportRun::OnProfileWillBeDestroyed(Profile* profile) {
  profile_observations_.RemoveObservation(profile);
  for (size_t t = 0; t < targets_.size(); ++t) {
    Target& target = targets_[t];
    if (target.profile != profile) {
      continue;
    }
    target.profile = nullptr;
    target.keep_alive.reset();
    target.failed = true;
    for (size_t i = 0; i < runs_.size(); ++i) {
      Run& run = runs_[i];
      if (run.target != t) {
        continue;
      }
      if (current_run_ == i && host_) {
        host_->Cancel();
      } else if (current_run_ == i && run.safari_zip) {
        current_run_.reset();
        PostToSelf(base::BindOnce(&ImportRun::StartNextRun,
                                  weak_factory_.GetWeakPtr()));
      }
      // The session's password stores belong to `profile`: it must go now.
      run.conflicts.clear();
      run.session.reset();
      run.safari_zip.reset();
      if (run.resolve_callback) {
        std::move(run.resolve_callback).Run(std::nullopt);
      }
      run.ended = true;
      failed_ = true;
      EndOpenRows(i, ItemError::kInternal);
    }
  }
  MaybeFinish();
  registry_->OnRunMaybeIdle(this);
}

// Rows and events -------------------------------------------------------------

void ImportRun::MaybeFinish() {
  if (finished_ || !started_ || host_) {
    return;
  }
  if (!cancelling_ && (!targets_ready_ || next_run_ < runs_.size())) {
    return;
  }
  for (const ProgressRow& row : rows_) {
    if (!row.IsTerminal() && row.state != RowState::kNeedsChoice) {
      return;
    }
  }
  outcome_cancelled_ = cancelling_;
  if (page_profile_ && std::ranges::any_of(rows_, [](const ProgressRow& row) {
        return row.state == RowState::kDone;
      })) {
    page_profile_->GetPrefs()->SetBoolean(importer::kBrowserImportCompletedPref,
                                          true);
  }
  // `import-finished` is the last event of this import (A.5).
  SendEvent("import-finished",
            base::DictValue().Set("summary", SummaryValue()));
  finished_ = true;
  registry_->OnRunMaybeIdle(this);
}

void ImportRun::SetRow(size_t row,
                       RowState state,
                       std::optional<ItemError> error) {
  rows_[row].state = state;
  rows_[row].error = error;
  // Counts belong to the password outcome (ApplyPasswordSummary()).
  rows_[row].counts.reset();
  if (state != RowState::kSkipped && state != RowState::kFailed) {
    rows_[row].offer_csv = false;
  }
}

void ImportRun::SendProgress(size_t row) {
  if (finished_) {
    return;
  }
  SendEvent("import-progress",
            base::DictValue().Set("row", rows_[row].ToValue()));
}

void ImportRun::SendEvent(std::string_view name, base::DictValue payload) {
  payload.Set("import_id", import_id_);
  payload.Set("seq", ++seq_);
  registry_->Dispatch(*this, name, payload);
}

std::optional<size_t> ImportRun::RowIndexFor(size_t run,
                                             ImportItem item) const {
  if (run >= runs_.size()) {
    return std::nullopt;
  }
  for (size_t row : runs_[run].rows) {
    if (rows_[row].item == item) {
      return row;
    }
  }
  return std::nullopt;
}

base::DictValue ImportRun::SummaryValue() const {
  base::ListValue conflict_groups;
  for (size_t i = 0; i < runs_.size(); ++i) {
    if (runs_[i].conflicts.empty()) {
      continue;
    }
    base::ListValue conflicts;
    for (const ChromiumPasswordImportSession::ConflictEntry& conflict :
         runs_[i].conflicts) {
      // Site and username only: the session never keeps the password.
      conflicts.Append(base::DictValue()
                           .Set("id", conflict.id)
                           .Set("site", conflict.url)
                           .Set("username", conflict.username));
    }
    conflict_groups.Append(base::DictValue()
                               .Set("run_id", plan_.runs[i].run_id)
                               .Set("conflicts", std::move(conflicts)));
  }

  // Slice 12: a copy that failed (usually because the source browser is
  // running and writing the file) can succeed after quitting it.
  bool quit_and_retry = false;
  for (const ProgressRow& row : rows_) {
    quit_and_retry |= row.error == ItemError::kSourceUnreadable;
  }

  base::DictValue summary;
  summary.Set("import_id", import_id_);
  summary.Set("outcome", outcome_cancelled_ ? "cancelled"
                         : failed_          ? "failed"
                                            : "completed");
  if (failed_ && !outcome_cancelled_) {
    summary.Set("error", ItemErrorName(ItemError::kInternal));
  } else {
    summary.Set("error", base::Value());
  }
  summary.Set("rows", RowsValue());
  summary.Set("password_conflicts", std::move(conflict_groups));
  summary.Set("quit_source_and_retry", quit_and_retry);
  summary.Set("next",
              base::DictValue()
                  .Set("offer_default_browser", plan_.offer_default_browser)
                  .Set("extensions_to_reinstall", 0)
                  .Set("magician_feed_available", false));
  return summary;
}

// ImportRunRegistry -----------------------------------------------------------

// static
ImportRunRegistry& ImportRunRegistry::Get() {
  static base::NoDestructor<ImportRunRegistry> registry;
  return *registry;
}

ImportRunRegistry::ImportRunRegistry() = default;
ImportRunRegistry::~ImportRunRegistry() = default;

void ImportRunRegistry::AddPage(Page* page) {
  pages_.AddObserver(page);
}

void ImportRunRegistry::RemovePage(Page* page) {
  pages_.RemoveObserver(page);
  if (current_ && !HasPagesFor(current_->owner_profile_path())) {
    // The last import page of its profile closed: nobody can choose any
    // more.
    current_->ResolveAllConflictsKeepingSaved();
  }
}

bool ImportRunRegistry::HasPagesFor(const base::FilePath& profile_path) {
  for (Page& page : pages_) {
    if (page.GetPageProfilePath() == profile_path) {
      return true;
    }
  }
  return false;
}

bool ImportRunRegistry::IsBusy() const {
  return csv_busy_ || (current_ && current_->IsRunning());
}

base::ScopedClosureRunner ImportRunRegistry::ReserveCsv() {
  if (IsBusy()) {
    return {};
  }
  csv_busy_ = true;
  return base::ScopedClosureRunner(base::BindOnce(
      [](base::WeakPtr<ImportRunRegistry> registry) {
        if (registry) {
          registry->csv_busy_ = false;
        }
      },
      weak_factory_.GetWeakPtr()));
}

ImportRun* ImportRunRegistry::StartRun(std::unique_ptr<ImportRun> run) {
  CHECK(!IsBusy());
  if (current_) {
    // A new import replaces the finished one; its conflicts keep the saved
    // passwords, and it stays until its sessions have written.
    current_->ResolveAllConflictsKeepingSaved();
    if (current_->IsIdle()) {
      current_.reset();
    } else {
      retired_.push_back(std::move(current_));
    }
  }
  current_ = std::move(run);
  current_->Start();
  return current_.get();
}

void ImportRunRegistry::Dispatch(const ImportRun& run,
                                 std::string_view name,
                                 const base::DictValue& payload) {
  for (Page& page : pages_) {
    if (page.GetPageProfilePath() == run.owner_profile_path()) {
      page.OnImportEvent(name, payload);
    }
  }
}

void ImportRunRegistry::OnRunMaybeIdle(ImportRun* run) {
  // Never delete a run from inside its own call stack.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&ImportRunRegistry::DeleteIdleRuns,
                                weak_factory_.GetWeakPtr()));
}

void ImportRunRegistry::DeleteIdleRuns() {
  std::erase_if(retired_, [](const std::unique_ptr<ImportRun>& run) {
    return run->IsIdle();
  });
  // A finished import is forgotten once nothing waits (A.4).
  if (current_ && current_->IsIdle()) {
    current_.reset();
  }
}

}  // namespace magican::browser_import
