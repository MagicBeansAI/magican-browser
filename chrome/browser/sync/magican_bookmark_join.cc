// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/sync/magican_bookmark_join.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/files/file_path.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_writer.h"
#include "base/memory/weak_ptr.h"
#include "base/task/thread_pool.h"
#include "base/uuid.h"
#include "chrome/browser/magican/sync/magican_sync_service.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sync/local_or_syncable_bookmark_sync_service_factory.h"
#include "components/bookmarks/browser/bookmark_codec.h"
#include "components/sync_bookmarks/bookmark_model_view.h"
#include "components/sync_bookmarks/bookmark_sync_service.h"

namespace magican::sync {
namespace {

using Service = sync_bookmarks::BookmarkSyncService;

Service* JoinService(Profile& profile, std::string_view expected_sync_id) {
  if (!profile.IsRegularProfile() || profile.IsOffTheRecord() ||
      profile.IsGuestSession()) {
    return nullptr;
  }
  const auto saved = ReadSyncSettings(*profile.GetPrefs());
  const auto active = ActiveSyncSettings(profile);
  if (expected_sync_id.empty() || !saved || !active ||
      saved->route != SyncRoute::kPipe || active->route != SyncRoute::kPipe ||
      saved->sync_profile_id != expected_sync_id ||
      active->sync_profile_id != expected_sync_id) {
    return nullptr;
  }
  auto* service =
      LocalOrSyncableBookmarkSyncServiceFactory::GetForProfile(&profile);
  return service && service->bookmark_model_view() &&
                 service->bookmark_model_view()->loaded() &&
                 !service->IsTrackingMetadata()
             ? service
             : nullptr;
}

std::optional<std::string> LocalBookmarkSnapshot(Service& service) {
  auto* model = service.bookmark_model_view();
  if (!model->bookmark_bar_node() || !model->other_node() ||
      !model->mobile_node()) {
    return std::nullopt;
  }
  return base::WriteJson(bookmarks::BookmarkCodec().Encode(
      model->bookmark_bar_node(), model->other_node(), model->mobile_node(),
      /*sync_metadata_str=*/std::string()));
}

BookmarkJoinOutcome MapResult(Service::JoinResult result) {
  switch (result) {
    case Service::JoinResult::kApplied:
      return BookmarkJoinOutcome::kApplied;
    case Service::JoinResult::kScopeChanged:
      return BookmarkJoinOutcome::kWrongSet;
    case Service::JoinResult::kUnreadable:
      return BookmarkJoinOutcome::kUnreadable;
    case Service::JoinResult::kTooLarge:
      return BookmarkJoinOutcome::kTooLarge;
  }
}

void StartStagedJoin(
    base::WeakPtr<Profile> profile,
    std::string expected_sync_profile_id,
    BookmarkJoinChoice choice,
    base::RepeatingCallback<bool()> current_sign_in_set,
    base::OnceClosure start_bookmark_sync,
    base::OnceCallback<void(BookmarkJoinOutcome)> reply,
    std::string attempt_id,
    std::optional<std::string> backup,
    bool backup_written) {
  if (!backup_written) {
    std::move(reply).Run(BookmarkJoinOutcome::kBackupFailed);
    return;
  }
  if (!profile || !current_sign_in_set.Run()) {
    std::move(reply).Run(BookmarkJoinOutcome::kWrongSet);
    return;
  }
  auto* service = JoinService(*profile, expected_sync_profile_id);
  if (!service) {
    std::move(reply).Run(BookmarkJoinOutcome::kUnavailable);
    return;
  }
  auto guard = base::BindRepeating(
      [](base::WeakPtr<Profile> profile, const std::string& expected_sync_id,
         base::RepeatingCallback<bool()> current_sign_in_set,
         const std::optional<std::string>& backup) {
        if (!profile || !current_sign_in_set.Run()) {
          return false;
        }
        auto* service = JoinService(*profile, expected_sync_id);
        return service && (!backup || LocalBookmarkSnapshot(*service) == backup);
      },
      profile, std::move(expected_sync_profile_id),
      std::move(current_sign_in_set), std::move(backup));
  if (!guard.Run()) {
    std::move(reply).Run(BookmarkJoinOutcome::kBackupFailed);
    return;
  }
  auto [on_join, on_refused] = base::SplitOnceCallback(std::move(reply));
  const bool armed = service->PrepareInitialBookmarkJoin(
      choice == BookmarkJoinChoice::kReplace
          ? Service::JoinDisposition::kReplace
          : Service::JoinDisposition::kKeep,
      std::move(guard),
      base::BindOnce(
          [](base::OnceCallback<void(BookmarkJoinOutcome)> reply,
             Service::JoinResult result) {
            std::move(reply).Run(MapResult(result));
          },
          std::move(on_join)),
      std::move(attempt_id));
  if (armed) {
    std::move(start_bookmark_sync).Run();
  } else {
    std::move(on_refused).Run(BookmarkJoinOutcome::kUnavailable);
  }
}

}  // namespace

void StageBookmarkJoin(
    Profile& profile,
    std::string expected_sync_profile_id,
    BookmarkJoinChoice choice,
    base::RepeatingCallback<bool()> current_sign_in_set,
    base::OnceClosure start_bookmark_sync,
    base::OnceCallback<void(BookmarkJoinOutcome)> reply,
    std::string attempt_id) {
  if (!current_sign_in_set || !current_sign_in_set.Run() ||
      !start_bookmark_sync) {
    std::move(reply).Run(BookmarkJoinOutcome::kWrongSet);
    return;
  }
  if (choice == BookmarkJoinChoice::kKeep) {
    StartStagedJoin(profile.GetWeakPtr(), std::move(expected_sync_profile_id),
                    choice, std::move(current_sign_in_set),
                    std::move(start_bookmark_sync), std::move(reply),
                    std::move(attempt_id),
                    std::nullopt, /*backup_written=*/true);
    return;
  }
  auto* service = JoinService(profile, expected_sync_profile_id);
  auto backup = service ? LocalBookmarkSnapshot(*service) : std::nullopt;
  if (!backup) {
    std::move(reply).Run(BookmarkJoinOutcome::kBackupFailed);
    return;
  }
  const auto path = profile.GetPath().AppendASCII(
      "MagicanBookmarksBeforeJoin-" +
      base::Uuid::GenerateRandomV4().AsLowercaseString() + ".json");
  auto write = base::BindOnce(
      [](base::FilePath path, std::string snapshot) {
        return base::ImportantFileWriter::WriteFileAtomically(path, snapshot);
      },
      path, *backup);
  auto [on_write, on_post_failure] = base::SplitOnceCallback(std::move(reply));
  auto complete = base::BindOnce(
      &StartStagedJoin, profile.GetWeakPtr(),
      std::move(expected_sync_profile_id), choice,
      std::move(current_sign_in_set), std::move(start_bookmark_sync),
      std::move(on_write), std::move(attempt_id), std::move(backup));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
          std::move(write), std::move(complete))) {
    std::move(on_post_failure).Run(BookmarkJoinOutcome::kBackupFailed);
  }
}

}  // namespace magican::sync
