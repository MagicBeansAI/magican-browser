// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/paired_join_journal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <utility>

#include "base/files/file_util.h"
#include "base/check.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/no_destructor.h"
#include "base/synchronization/lock.h"
#include "base/uuid.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"
#include "chrome/common/chrome_constants.h"
#include "chrome/common/pref_names.h"
#include "components/sync/base/pref_names.h"
#include "base/posix/eintr_wrapper.h"
#include "base/threading/scoped_blocking_call.h"

namespace magican::welcome {
namespace {
constexpr char kJournal[] = "MagicanPairedJoinPending.json";
constexpr char kCompletedJournal[] = "MagicanPairedJoinCompleted.json";
constexpr char kLock[] = ".MagicanPairedJoinPending.lock";
constexpr size_t kMaxJournalBytes = 64 * 1024;

struct CompletionTestHook {
  base::Lock lock;
  base::RepeatingClosure callback GUARDED_BY(lock);
};
struct PublicationTestHook {
  base::Lock lock;
  base::RepeatingCallback<bool()> allow_sync GUARDED_BY(lock);
};
PublicationTestHook& PublicationHook() {
  static base::NoDestructor<PublicationTestHook> hook;
  return *hook;
}
bool SyncPublicationDirectory(int dir) {
  base::RepeatingCallback<bool()> allow;
  {
    base::AutoLock hold(PublicationHook().lock);
    allow = PublicationHook().allow_sync;
  }
  return (!allow || allow.Run()) && HANDLE_EINTR(fsync(dir)) == 0;
}
CompletionTestHook& TestHook() {
  static base::NoDestructor<CompletionTestHook> hook;
  return *hook;
}

struct LockedProfile {
  base::ScopedFD directory;
  base::ScopedFD lock;
};

std::optional<LockedProfile> LockProfile(const base::FilePath& profile) {
  if (!profile.IsAbsolute())
    return std::nullopt;
  base::ScopedFD dir(HANDLE_EINTR(open(profile.value().c_str(),
      O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)));
  if (!dir.is_valid())
    return std::nullopt;
  base::ScopedFD lock(HANDLE_EINTR(openat(dir.get(), kLock,
      O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600)));
  struct stat metadata = {};
  if (!lock.is_valid() || fstat(lock.get(), &metadata) != 0 ||
      !S_ISREG(metadata.st_mode) || metadata.st_uid != geteuid() ||
      (metadata.st_mode & 077) != 0 ||
      HANDLE_EINTR(flock(lock.get(), LOCK_EX)) != 0)
    return std::nullopt;
  return LockedProfile{std::move(dir), std::move(lock)};
}

PairedJournalRead ReadLocked(int dir, const char* name = kJournal,
                             PairedJournalState present = PairedJournalState::kPresent) {
  base::ScopedFD file(HANDLE_EINTR(openat(dir, name,
      O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)));
  if (!file.is_valid())
    return {errno == ENOENT ? PairedJournalState::kAbsent
                            : PairedJournalState::kError, {}};
  struct stat metadata = {};
  if (fstat(file.get(), &metadata) != 0 || !S_ISREG(metadata.st_mode) ||
      metadata.st_uid != geteuid() || (metadata.st_mode & 077) != 0 ||
      metadata.st_size <= 0 ||
      static_cast<uint64_t>(metadata.st_size) > kMaxJournalBytes)
    return {};
  std::string data(static_cast<size_t>(metadata.st_size), '\0');
  size_t offset = 0;
  while (offset < data.size()) {
    const ssize_t n = HANDLE_EINTR(read(file.get(), data.data() + offset,
                                         data.size() - offset));
    if (n <= 0)
      return {};
    offset += static_cast<size_t>(n);
  }
  return {present, std::move(data)};
}
std::optional<base::DictValue> ReadSyncedJson(const base::FilePath& directory,
                                              const char* name) {
  base::ScopedFD dir(HANDLE_EINTR(open(directory.value().c_str(),
      O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)));
  if (!dir.is_valid())
    return std::nullopt;
  base::ScopedFD file(HANDLE_EINTR(openat(dir.get(), name,
      O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)));
  struct stat before = {}, current = {};
  if (!file.is_valid() || fstat(file.get(), &before) != 0 ||
      !S_ISREG(before.st_mode) || before.st_uid != geteuid() ||
      before.st_size <= 0 || before.st_size > 16 * 1024 * 1024)
    return std::nullopt;
  std::string bytes(static_cast<size_t>(before.st_size), '\0');
  size_t offset = 0;
  while (offset < bytes.size()) {
    const ssize_t n = HANDLE_EINTR(read(file.get(), bytes.data() + offset,
                                         bytes.size() - offset));
    if (n <= 0)
      return std::nullopt;
    offset += static_cast<size_t>(n);
  }
  if (HANDLE_EINTR(fsync(file.get())) != 0 ||
      fstatat(dir.get(), name, &current, AT_SYMLINK_NOFOLLOW) != 0 ||
      current.st_dev != before.st_dev || current.st_ino != before.st_ino ||
      HANDLE_EINTR(fsync(dir.get())) != 0)
    return std::nullopt;
  return base::JSONReader::ReadDict(bytes, base::JSON_PARSE_RFC);
}
}  // namespace

PairedJournalRead ReadPairedJoinJournal(const base::FilePath& profile) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  auto locked = LockProfile(profile);
  if (!locked)
    return {};
  auto pending = ReadLocked(locked->directory.get());
  return pending.state == PairedJournalState::kAbsent
      ? ReadLocked(locked->directory.get(), kCompletedJournal,
                   PairedJournalState::kCompleted)
      : std::move(pending);
}

bool CreatePairedJoinJournal(const base::FilePath& profile,
                             std::string_view record) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (record.empty() || record.size() > kMaxJournalBytes)
    return false;
  auto locked = LockProfile(profile);
  if (!locked)
    return false;
  const int dir = locked->directory.get();
  const std::string temporary = std::string(".MagicanPairedJoinStaging-") +
                                base::Uuid::GenerateRandomV4().AsLowercaseString();
  base::ScopedFD file(HANDLE_EINTR(openat(dir, temporary.c_str(),
      O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)));
  if (!file.is_valid())
    return false;
  const bool ready = fchmod(file.get(), 0600) == 0 &&
                     base::WriteFileDescriptor(file.get(), record) &&
                     HANDLE_EINTR(fsync(file.get())) == 0;
  // Link publication is atomic and cannot replace an existing journal.
  // A crash before publication leaves only an unreferenced staging file; no
  // caller may send until the published link and directory have been synced.
  const bool published = ready &&
      HANDLE_EINTR(linkat(dir, temporary.c_str(), dir, kJournal, 0)) == 0;
  bool durable = published && SyncPublicationDirectory(dir);
  if (durable) {
    // A new durable pending record supersedes the previous completion. Remove
    // the old fallback only after publishing the new attempt, so a later
    // definite non-send cannot expose an unrelated older completion.
    const int removed = HANDLE_EINTR(unlinkat(dir, kCompletedJournal, 0));
    durable = (removed == 0 || errno == ENOENT) && SyncPublicationDirectory(dir);
  }
  HANDLE_EINTR(unlinkat(dir, temporary.c_str(), 0));
  return durable;
}

bool VerifyDurablePairedJoinJournal(const base::FilePath& profile,
                                    std::string_view expected) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  auto locked = LockProfile(profile);
  if (!locked)
    return false;
  const int dir = locked->directory.get();
  const auto current = ReadLocked(dir);
  if (current.state != PairedJournalState::kPresent || current.record != expected)
    return false;
  base::ScopedFD file(HANDLE_EINTR(openat(dir, kJournal,
      O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)));
  struct stat opened = {}, named = {};
  if (!file.is_valid() || fstat(file.get(), &opened) != 0 ||
      !S_ISREG(opened.st_mode) || opened.st_uid != geteuid() ||
      (opened.st_mode & 077) != 0 || opened.st_size <= 0 ||
      static_cast<uint64_t>(opened.st_size) != expected.size())
    return false;
  std::string bytes(static_cast<size_t>(opened.st_size), '\0');
  size_t offset = 0;
  while (offset < bytes.size()) {
    const ssize_t count = HANDLE_EINTR(read(file.get(), bytes.data() + offset,
                                            bytes.size() - offset));
    if (count <= 0)
      return false;
    offset += static_cast<size_t>(count);
  }
  return bytes == expected && HANDLE_EINTR(fsync(file.get())) == 0 &&
         fstatat(dir, kJournal, &named, AT_SYMLINK_NOFOLLOW) == 0 &&
         named.st_dev == opened.st_dev && named.st_ino == opened.st_ino &&
         SyncPublicationDirectory(dir);
}

base::ScopedClosureRunner OverrideJoinPublicationSyncForTesting(
    base::RepeatingCallback<bool()> allow_sync) {
  {
    base::AutoLock hold(PublicationHook().lock);
    CHECK(!PublicationHook().allow_sync);
    PublicationHook().allow_sync = std::move(allow_sync);
  }
  return base::ScopedClosureRunner(base::BindOnce([] {
    base::AutoLock hold(PublicationHook().lock);
    PublicationHook().allow_sync.Reset();
  }));
}

bool VerifyPairedJoinPrefs(const base::FilePath& profile,
                           std::string_view sync_id,
                           const base::DictValue& expected_pending) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  auto locked = LockProfile(profile);
  if (!locked)
    return false;
  const int dir = locked->directory.get();
  base::ScopedFD file(HANDLE_EINTR(openat(dir, chrome::kPreferencesFilename,
      O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)));
  struct stat metadata = {};
  if (!file.is_valid() || fstat(file.get(), &metadata) != 0 ||
      !S_ISREG(metadata.st_mode) || metadata.st_uid != geteuid() ||
      metadata.st_size <= 0 || metadata.st_size > 16 * 1024 * 1024)
    return false;
  std::string bytes(static_cast<size_t>(metadata.st_size), '\0');
  size_t offset = 0;
  while (offset < bytes.size()) {
    const ssize_t n = HANDLE_EINTR(read(file.get(), bytes.data() + offset,
                                         bytes.size() - offset));
    if (n <= 0)
      return false;
    offset += static_cast<size_t>(n);
  }
  const auto prefs = base::JSONReader::ReadDict(bytes, base::JSON_PARSE_RFC);
  const auto* pending = prefs ? prefs->FindDictByDottedPath(sync::kPairedBookmarkJoinPref) : nullptr;
  const auto* completed = prefs ? prefs->FindDictByDottedPath(sync::kCompletedPairedBookmarkJoinPref) : nullptr;
  const auto* completed_pending = completed ? completed->FindDict("pending") : nullptr;
  const auto* completed_attempt = completed ? completed->FindString("attempt") : nullptr;
  const auto* scope = prefs ? prefs->FindDictByDottedPath(sync::kSyncPipeScopePref) : nullptr;
  const auto* id = prefs ? prefs->FindStringByDottedPath(sync::kSyncProfileIdPref) : nullptr;
  const auto* route = prefs ? prefs->FindStringByDottedPath(sync::kSyncRoutePref) : nullptr;
  const bool staged = pending && *pending == expected_pending;
  const bool finished = (!pending || pending->empty()) && completed_pending &&
                        *completed_pending == expected_pending && completed_attempt &&
                        !completed_attempt->empty();
  if ((!staged && !finished) || !scope || *scope != expected_pending ||
      !id || *id != sync_id ||
      !route || *route != sync::kRoutePipe ||
      prefs->FindBoolByDottedPath(syncer::prefs::kEnableLocalSyncBackend) != true)
    return false;
  struct stat current = {};
  return HANDLE_EINTR(fsync(file.get())) == 0 &&
         fstatat(dir, chrome::kPreferencesFilename, &current, AT_SYMLINK_NOFOLLOW) == 0 &&
         current.st_dev == metadata.st_dev && current.st_ino == metadata.st_ino &&
         HANDLE_EINTR(fsync(dir)) == 0;
}

bool VerifyAllPairedJoinPrefs(
    const std::vector<PairedJoinPrefExpectation>& expected) {
  if (expected.empty())
    return false;
  for (const auto& entry : expected) {
    if (!VerifyPairedJoinPrefs(entry.profile, entry.sync_id, entry.pending))
      return false;
  }
  return true;
}

bool VerifyCompletedPairedJoinPrefs(const base::FilePath& profile,
                                    std::string_view sync_id,
                                    const base::DictValue& expected_pending,
                                    std::string_view attempt_id) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const auto prefs = ReadSyncedJson(profile, chrome::kPreferencesFilename);
  const auto* completed = prefs ? prefs->FindDictByDottedPath(
      sync::kCompletedPairedBookmarkJoinPref) : nullptr;
  const auto* pending = prefs ? prefs->FindDictByDottedPath(
      sync::kPairedBookmarkJoinPref) : nullptr;
  const auto* scope = prefs ? prefs->FindDictByDottedPath(
      sync::kSyncPipeScopePref) : nullptr;
  const auto* saved_pending = completed ? completed->FindDict("pending") : nullptr;
  const auto* saved_attempt = completed ? completed->FindString("attempt") : nullptr;
  const auto* id = prefs ? prefs->FindStringByDottedPath(sync::kSyncProfileIdPref) : nullptr;
  const auto* route = prefs ? prefs->FindStringByDottedPath(sync::kSyncRoutePref) : nullptr;
  return completed && saved_pending && *saved_pending == expected_pending &&
         saved_attempt && *saved_attempt == attempt_id && !attempt_id.empty() &&
         (!pending || pending->empty()) && scope && *scope == expected_pending &&
         id && *id == sync_id && route && *route == sync::kRoutePipe &&
         prefs->FindBoolByDottedPath(syncer::prefs::kEnableLocalSyncBackend) == true &&
         prefs->FindBoolByDottedPath(sync::kSyncBookmarksPref).value_or(true);
}

bool VerifyPairedJoinMapping(const base::FilePath& user_data,
                             std::string_view key,
                             std::string_view directory) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const auto data = ReadSyncedJson(user_data, chrome::kLocalStateFilename);
  const auto* mappings = data ? data->FindDictByDottedPath(prefs::kMagicanWorkspaceProfiles) : nullptr;
  const auto* actual = mappings ? mappings->FindString(key) : nullptr;
  return actual && *actual == directory;
}

bool VerifyPairedJoinResume(const base::FilePath& owner_profile) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const auto data = ReadSyncedJson(owner_profile, chrome::kPreferencesFilename);
  return data && data->FindBoolByDottedPath(sync::kResumePairedJoinPlanPref) == true;
}

bool ClearPairedJoinJournal(const base::FilePath& profile,
                            std::string_view expected) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  auto locked = LockProfile(profile);
  if (!locked)
    return false;
  const int dir = locked->directory.get();
  const auto current = ReadLocked(dir);
  if (current.state != PairedJournalState::kPresent ||
      current.record != expected)
    return false;
  return unlinkat(dir, kJournal, 0) == 0 && HANDLE_EINTR(fsync(dir)) == 0;
}

bool CompletePairedJoinJournal(const base::FilePath& profile,
                               std::string_view expected,
                               base::RepeatingCallback<bool(base::OnceCallback<bool()>)> fence) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  auto locked = LockProfile(profile);
  if (!locked)
    return false;
  const int dir = locked->directory.get();
  const auto current = ReadLocked(dir);
  if (current.state == PairedJournalState::kAbsent) {
    const auto completed = ReadLocked(dir, kCompletedJournal,
                                      PairedJournalState::kCompleted);
    return completed.state == PairedJournalState::kCompleted &&
           completed.record == expected && HANDLE_EINTR(fsync(dir)) == 0;
  }
  if (current.state != PairedJournalState::kPresent || current.record != expected)
    return false;
  base::RepeatingClosure before;
  {
    base::AutoLock hold(TestHook().lock);
    before = TestHook().callback;
  }
  if (before)
    before.Run();
  // Atomic rename retains the complete attempt on either side of a crash.
  // Replacing an older completion is safe while this exact pending file exists.
  auto rename = base::BindOnce([](int dir) {
    return HANDLE_EINTR(renameat(dir, kJournal, dir, kCompletedJournal)) == 0;
  }, dir);
  const bool renamed = fence ? fence.Run(std::move(rename)) : std::move(rename).Run();
  return renamed && HANDLE_EINTR(fsync(dir)) == 0;
}

bool DiscardCompletedPairedJoinJournal(const base::FilePath& profile,
                                       std::string_view expected) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  auto locked = LockProfile(profile);
  if (!locked)
    return false;
  const int dir = locked->directory.get();
  const auto pending = ReadLocked(dir);
  const auto completed = ReadLocked(dir, kCompletedJournal,
                                    PairedJournalState::kCompleted);
  if (pending.state != PairedJournalState::kAbsent ||
      completed.state != PairedJournalState::kCompleted ||
      completed.record != expected)
    return false;
  return HANDLE_EINTR(unlinkat(dir, kCompletedJournal, 0)) == 0 &&
         HANDLE_EINTR(fsync(dir)) == 0;
}

base::ScopedClosureRunner OverrideBeforeJoinCompletionForTesting(
    base::RepeatingClosure callback) {
  {
    base::AutoLock hold(TestHook().lock);
    CHECK(!TestHook().callback);
    TestHook().callback = std::move(callback);
  }
  return base::ScopedClosureRunner(base::BindOnce([] {
    base::AutoLock hold(TestHook().lock);
    TestHook().callback.Reset();
  }));
}
}  // namespace magican::welcome
