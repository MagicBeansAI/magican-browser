// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/external_process_importer_host.h"

#include <memory>
#include <optional>

#include "base/functional/bind.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/bookmarks/bookmark_model_factory.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/importer/chromium_import_ledger.h"
#include "chrome/browser/importer/chromium_import_snapshot_dir.h"
#include "chrome/browser/importer/chromium_password_import_session.h"
#include "chrome/browser/importer/external_process_importer_client.h"
#include "chrome/browser/importer/firefox_profile_lock.h"
#include "chrome/browser/importer/importer_lock_dialog.h"
#include "chrome/browser/importer/importer_progress_observer.h"
#include "chrome/browser/importer/in_process_importer_bridge.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/search_engines/template_url_service_factory.h"
#include "chrome/common/importer/chromium_browser_registry.h"
#include "chrome/common/importer/profile_import.mojom.h"
#include "components/bookmarks/browser/bookmark_model.h"
#include "components/os_crypt/async/browser/os_crypt_async.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "components/prefs/pref_service.h"
#include "components/search_engines/template_url_service.h"
#include "content/public/browser/browser_thread.h"

using bookmarks::BookmarkModel;
using content::BrowserThread;

namespace {

// Deletes `dir` (may be null) on a worker, then sweeps leftovers.
void DeleteSnapshotDirSoon(std::unique_ptr<ChromiumImportSnapshotDir> dir) {
  base::ThreadPool::PostTask(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
       base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
      base::BindOnce(
          [](std::unique_ptr<ChromiumImportSnapshotDir> dir) {
            dir.reset();
            ChromiumImportSnapshotDir::SweepStale(base::FilePath());
          },
          std::move(dir)));
}

}  // namespace

ExternalProcessImporterHost::ExternalProcessImporterHost()
    : headless_(false),
      parent_window_(gfx::NativeWindow()),
      observer_(nullptr),
      profile_(nullptr),
      is_source_readable_(true),
      client_(nullptr),
      items_(0),
      cancelled_(false) {}

void ExternalProcessImporterHost::Cancel() {
  cancelled_ = true;
  // A cancelled import (or a dead import process) writes no passwords later.
  if (chromium_password_session_) {
    chromium_password_session_->Cancel();
  }
  // There is only a |client_| if the import was started.
  if (client_)
    client_->Cancel();
  NotifyImportEnded();  // Tells the observer that we're done, and deletes us.
}

void ExternalProcessImporterHost::StartImportSettings(
    const user_data_importer::SourceProfile& source_profile,
    Profile* target_profile,
    uint16_t items,
    ProfileWriter* writer) {
  // We really only support importing from one host at a time.
  CHECK(!profile_, base::NotFatalUntil::M161);
  CHECK(target_profile, base::NotFatalUntil::M161);

  profile_ = target_profile;
  writer_ = writer;
  source_profile_ = source_profile;
  items_ = items;

  if (source_profile_.importer_type == user_data_importer::TYPE_CHROMIUM) {
    // Passwords need the user's consent, expressed by a password session
    // bound to exactly this source and target. Otherwise they are not read.
    DropPasswordsUnlessSessionBound();
    source_profile_.require_complete_copy = require_complete_chromium_copy_;
    if (require_complete_chromium_copy_) {
      source_profile_.bookmarks_watermark = base::Time();
      source_profile_.history_watermark = base::Time();
    } else {
      // Import again: read only what is newer than the last import into this
      // profile.
      std::optional<importer::ChromiumImportLedgerEntry> ledger =
          importer::ReadChromiumImportLedgerEntry(
              *target_profile->GetPrefs(),
              importer::MakeChromiumImportSourceKey(
                  source_profile_.browser_id, source_profile_.profile_dir));
      source_profile_.bookmarks_watermark =
          ledger ? ledger->bookmarks_watermark : base::Time();
      source_profile_.history_watermark =
          ledger ? ledger->history_watermark : base::Time();
    }
  }

  if (!CheckForFirefoxLock(source_profile)) {
    Cancel();
    return;
  }

  CheckForLoadedModels(items_);

  if (source_profile_.importer_type == user_data_importer::TYPE_CHROMIUM
#if BUILDFLAG(IS_MAC)
      || (source_profile_.importer_type == user_data_importer::TYPE_SAFARI &&
          (items_ & user_data_importer::HISTORY))
#endif
  ) {
    // The browser owns the directory the import process copies into, so a
    // dead import process can't leave the copies behind.
    waiting_for_snapshot_dir_ = true;
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
         base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(&ChromiumImportSnapshotDir::Create, base::FilePath()),
        base::BindOnce(
            [](base::WeakPtr<ExternalProcessImporterHost> host,
               std::unique_ptr<ChromiumImportSnapshotDir> dir) {
              if (host) {
                host->OnSnapshotDirCreated(std::move(dir));
                return;
              }
              // The import was cancelled meanwhile: delete off the UI thread.
              DeleteSnapshotDirSoon(std::move(dir));
            },
            weak_ptr_factory_.GetWeakPtr()));
  }

  LaunchImportIfReady();
}

void ExternalProcessImporterHost::DropPasswordsUnlessSessionBound() {
  if (!chromium_password_session_ ||
      !chromium_password_session_->IsBoundTo(source_profile_, profile_)) {
    chromium_password_session_ = nullptr;
    items_ &= ~user_data_importer::PASSWORDS;
  }
}

void ExternalProcessImporterHost::OnSnapshotDirCreated(
    std::unique_ptr<ChromiumImportSnapshotDir> dir) {
  snapshot_dir_ = std::move(dir);
  // Without a directory the import process reports every item unreadable.
  source_profile_.snapshot_dir =
      snapshot_dir_ ? snapshot_dir_->path() : base::FilePath();
  if (snapshot_dir_ && require_complete_chromium_copy_ &&
      (items_ & user_data_importer::FAVORITES)) {
    auto* os_crypt =
        g_browser_process ? g_browser_process->os_crypt_async() : nullptr;
    if (os_crypt) {
      os_crypt->GetInstance(
          base::BindOnce(&ExternalProcessImporterHost::ReadWorkspaceBookmarks,
                         weak_ptr_factory_.GetWeakPtr()));
    } else {
      ReadWorkspaceBookmarks(nullptr);
    }
    return;
  }
  waiting_for_snapshot_dir_ = false;
  LaunchImportIfReady();
}

void ExternalProcessImporterHost::ReadWorkspaceBookmarks(
    scoped_refptr<os_crypt_async::Encryptor> encryptor) {
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
          base::BindOnce(
              [](base::FilePath source,
                 scoped_refptr<os_crypt_async::Encryptor> encryptor) {
                return importer::ReadVerifiedWorkspaceBookmarks(
                    source, [&encryptor](const std::string& encrypted,
                                         std::string* cleartext) {
                      return encryptor &&
                             encryptor->DecryptString(encrypted, cleartext);
                    });
              },
              source_profile_.source_path, std::move(encryptor)),
          base::BindOnce(&ExternalProcessImporterHost::OnWorkspaceBookmarksRead,
                         weak_ptr_factory_.GetWeakPtr()))) {
    OnWorkspaceBookmarksRead(nullptr);
  }
}

void ExternalProcessImporterHost::OnWorkspaceBookmarksRead(
    chrome::mojom::VerifiedWorkspaceBookmarksPtr verified_bookmarks) {
  if (!verified_bookmarks) {
    NotifyImportItemFailed(user_data_importer::FAVORITES,
                           importer::ImportItemError::kSourceUnreadable);
    NotifyImportEnded();
    return;
  }
  verified_workspace_bookmarks_ = std::move(verified_bookmarks);
  waiting_for_snapshot_dir_ = false;
  LaunchImportIfReady();
}

void ExternalProcessImporterHost::NotifyImportStarted() {
  if (observer_)
    observer_->ImportStarted();
}

void ExternalProcessImporterHost::NotifyImportItemStarted(
    user_data_importer::ImportItem item) {
  if (observer_)
    observer_->ImportItemStarted(item);
}

void ExternalProcessImporterHost::NotifyImportItemEnded(
    user_data_importer::ImportItem item) {
  if (observer_)
    observer_->ImportItemEnded(item);
}

void ExternalProcessImporterHost::NotifyImportItemFailed(
    user_data_importer::ImportItem item,
    importer::ImportItemError error) {
  if (observer_) {
    observer_->ImportItemFailed(item, error);
  }
}

void ExternalProcessImporterHost::NotifyImportEnded(bool complete) {
  CHECK_CURRENTLY_ON(BrowserThread::UI, base::NotFatalUntil::M161);
  firefox_lock_.reset();
  if (require_complete_chromium_copy_ && !complete) {
    NotifyImportItemFailed(user_data_importer::HISTORY,
                           importer::ImportItemError::kSourceUnreadable);
  }
  if (observer_) {
    observer_->ImportEnded();
  }
  delete this;
}

ExternalProcessImporterHost::~ExternalProcessImporterHost() {
  // Delete this import's copies off the UI thread, and sweep anything an
  // earlier crash left behind (this runs on a normal end, a cancel, and when
  // the import process died).
  if (snapshot_dir_ ||
      source_profile_.importer_type == user_data_importer::TYPE_CHROMIUM) {
    DeleteSnapshotDirSoon(std::move(snapshot_dir_));
  }
}

void ExternalProcessImporterHost::LaunchImportIfReady() {
  if (bookmark_model_observation_for_loading_.IsObserving() ||
      template_service_subscription_ || !is_source_readable_ || cancelled_ ||
      waiting_for_snapshot_dir_) {
    return;
  }

  if (source_profile_.importer_type == user_data_importer::TYPE_CHROMIUM) {
    // Again, right before anything is copied: the session may have been
    // destroyed, used or cancelled since StartImportSettings().
    DropPasswordsUnlessSessionBound();
  }

  // This is the in-process half of the bridge, which catches data from the IPC
  // pipe and feeds it to the ProfileWriter. The external process half of the
  // bridge lives in the external process (see ProfileImportThread).
  // The ExternalProcessImporterClient created in the next line owns the bridge,
  // and will delete it.
  InProcessImporterBridge* bridge =
      new InProcessImporterBridge(writer_.get(),
                                  weak_ptr_factory_.GetWeakPtr());
  if (source_profile_.importer_type == user_data_importer::TYPE_CHROMIUM) {
    bridge->mark_chromium_source();
    bridge->set_chromium_source_key(
        importer::MakeChromiumImportSourceKey(source_profile_.browser_id,
                                              source_profile_.profile_dir),
        source_profile_.require_complete_copy);
    if (items_ & user_data_importer::PASSWORDS) {
      bridge->set_chromium_password_session(chromium_password_session_);
    }
  }
  client_ = new ExternalProcessImporterClient(
      weak_ptr_factory_.GetWeakPtr(), source_profile_, items_, bridge);
  client_->Start(std::move(verified_workspace_bookmarks_));
}

void ExternalProcessImporterHost::BookmarkModelLoaded(bool ids_reassigned) {
  bookmark_model_observation_for_loading_.Reset();

  LaunchImportIfReady();
}

void ExternalProcessImporterHost::BookmarkModelBeingDeleted() {
  bookmark_model_observation_for_loading_.Reset();
}

void ExternalProcessImporterHost::BookmarkModelChanged() {
}

void ExternalProcessImporterHost::OnTemplateURLServiceLoaded() {
  template_service_subscription_ = {};
  LaunchImportIfReady();
}

void ExternalProcessImporterHost::ShowWarningDialog() {
  CHECK(!headless_, base::NotFatalUntil::M161);
  importer::ShowImportLockDialog(
      parent_window_,
      base::BindOnce(&ExternalProcessImporterHost::OnImportLockDialogEnd,
                     weak_ptr_factory_.GetWeakPtr()));
}

void ExternalProcessImporterHost::OnImportLockDialogEnd(bool is_continue) {
  if (is_continue) {
    // User chose to continue, then we check the lock again to make
    // sure that Firefox has been closed. Try to import the settings
    // if successful. Otherwise, show a warning dialog.
    firefox_lock_->Lock();
    if (firefox_lock_->HasAcquired()) {
      is_source_readable_ = true;
      LaunchImportIfReady();
    } else {
      ShowWarningDialog();
    }
  } else {
    NotifyImportEnded();
  }
}

bool ExternalProcessImporterHost::CheckForFirefoxLock(
    const user_data_importer::SourceProfile& source_profile) {
  if (source_profile.importer_type != user_data_importer::TYPE_FIREFOX) {
    return true;
  }

  CHECK(!firefox_lock_.get(), base::NotFatalUntil::M161);
  firefox_lock_ =
      std::make_unique<FirefoxProfileLock>(source_profile.source_path);
  if (firefox_lock_->HasAcquired())
    return true;

  // If fail to acquire the lock, we set the source unreadable and
  // show a warning dialog, unless running without UI (in which case the import
  // must be aborted).
  is_source_readable_ = false;
  if (headless_)
    return false;

  ShowWarningDialog();
  return true;
}

void ExternalProcessImporterHost::CheckForLoadedModels(uint16_t items) {
  // A target profile must be loaded by StartImportSettings().
  CHECK(profile_, base::NotFatalUntil::M161);

  // BookmarkModel should be loaded before adding IE favorites. So we observe
  // the BookmarkModel if needed, and start the task after it has been loaded.
  if ((items & user_data_importer::FAVORITES) &&
      !writer_->BookmarkModelIsLoaded()) {
    bookmark_model_observation_for_loading_.Observe(
        BookmarkModelFactory::GetForBrowserContext(profile_));
  }

  // Observes the TemplateURLService if needed to import search engines from the
  // other browser. We also check to see if we're importing bookmarks because
  // we can import bookmark keywords from Firefox as search engines.
  if ((items & user_data_importer::SEARCH_ENGINES) ||
      (items & user_data_importer::FAVORITES)) {
    if (!writer_->TemplateURLServiceIsLoaded()) {
      TemplateURLService* model =
          TemplateURLServiceFactory::GetForProfile(profile_);
      template_service_subscription_ =
          model->RegisterOnLoadedCallback(base::BindOnce(
              &ExternalProcessImporterHost::OnTemplateURLServiceLoaded,
              weak_ptr_factory_.GetWeakPtr()));
      model->Load();
    }
  }
}
