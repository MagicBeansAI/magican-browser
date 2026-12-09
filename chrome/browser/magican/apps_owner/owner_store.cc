// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/owner_store.h"

#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <list>
#include <utility>

#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/no_destructor.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/strings/string_view_util.h"
#include "base/synchronization/lock.h"
#include "base/uuid.h"
#include "chrome/browser/magican/apps_owner/desktop_cua_fence.h"

namespace magican::apps_owner {
namespace {

constexpr int kDirFlags = O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW;
constexpr int kFileFlags = O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
constexpr char kDesktopAppData[] = "ai.magicbeans.magican.desktop";

bool LeafName(std::string_view name) {
  return !name.empty() && name.size() <= 128 && name != "." && name != ".." &&
         std::ranges::all_of(name, [](char ch) {
           return base::IsAsciiAlphaNumeric(ch) || ch == '-' || ch == '_' ||
                  ch == '.';
         });
}

bool OwnershipEnforced(int fd) {
  struct statfs volume = {};
  return HANDLE_EINTR(fstatfs(fd, &volume)) == 0 &&
         !(volume.f_flags & MNT_IGNORE_OWNERSHIP);
}

bool SyncStable(int fd) {
  // Match the Desktop durability boundary before advancing a Keychain anchor
  // or acknowledging a replay write. Only unsupported full-sync operations
  // may fall back to a normal sync.
  if (HANDLE_EINTR(fcntl(fd, F_FULLFSYNC)) == 0) {
    return true;
  }
  return (errno == ENOTSUP || errno == EINVAL) && HANDLE_EINTR(fsync(fd)) == 0;
}

bool StateFile(const struct stat& info) {
  return S_ISREG(info.st_mode) && info.st_uid == geteuid() &&
         (info.st_mode & 0077) == 0 && info.st_nlink == 1;
}

bool DirectoryAllowed(int fd, bool private_directory) {
  struct stat info = {};
  const mode_t disallowed_bits = private_directory ? 0077 : 0022;
  return fd >= 0 && HANDLE_EINTR(fstat(fd, &info)) == 0 &&
         S_ISDIR(info.st_mode) && info.st_uid == geteuid() &&
         (info.st_mode & disallowed_bits) == 0 && OwnershipEnforced(fd);
}

bool ExistingFileAllowed(int directory, const std::string& name) {
  struct stat info = {};
  if (HANDLE_EINTR(
          fstatat(directory, name.c_str(), &info, AT_SYMLINK_NOFOLLOW)) != 0) {
    return errno == ENOENT;
  }
  return StateFile(info);
}

base::expected<void, StoreError> CheckBrowserMarker(
    const StateDirectory& directory) {
  const auto marker = directory.Read(kOwnerMarker, 16);
  if (!marker.has_value()) {
    return base::unexpected(marker.error());
  }
  if (!*marker ||
      base::TrimWhitespaceASCII(**marker, base::TRIM_ALL) != "browser") {
    return base::unexpected(StoreError::kWrongOwner);
  }
  return base::ok();
}

struct CuaIoWaitQueue {
  base::Lock lock;
  std::list<int> waiters GUARDED_BY(lock);
};

CuaIoWaitQueue& CuaIoWaiters() {
  static base::NoDestructor<CuaIoWaitQueue> queue;
  return *queue;
}

class ScopedCuaIoWaiter {
 public:
  ScopedCuaIoWaiter() {
    auto& queue = CuaIoWaiters();
    base::AutoLock lock(queue.lock);
    position_ = queue.waiters.insert(queue.waiters.end(), 0);
  }
  ScopedCuaIoWaiter(const ScopedCuaIoWaiter&) = delete;
  ScopedCuaIoWaiter& operator=(const ScopedCuaIoWaiter&) = delete;
  ~ScopedCuaIoWaiter() {
    auto& queue = CuaIoWaiters();
    base::AutoLock lock(queue.lock);
    queue.waiters.erase(position_);
  }

  bool IsFirst() const {
    auto& queue = CuaIoWaiters();
    base::AutoLock lock(queue.lock);
    return position_ == queue.waiters.begin();
  }

 private:
  std::list<int>::iterator position_;
};

}  // namespace

StateDirectory::StateDirectory(base::ScopedFD directory)
    : directory_(std::move(directory)) {}

StateDirectory::~StateDirectory() = default;
StateDirectory::StateDirectory(StateDirectory&&) = default;
StateDirectory& StateDirectory::operator=(StateDirectory&&) = default;

base::expected<StateDirectory, StoreError> StateDirectory::OpenAppData(
    const base::FilePath& path) {
  if (!path.IsAbsolute()) {
    return base::unexpected(StoreError::kInvalid);
  }
  base::ScopedFD directory(HANDLE_EINTR(open(path.value().c_str(), kDirFlags)));
  if (!DirectoryAllowed(directory.get(), /*private_directory=*/false)) {
    return base::unexpected(StoreError::kUnavailable);
  }
  return StateDirectory(std::move(directory));
}

base::expected<StateDirectory, StoreError> StateDirectory::OpenDesktopAppData() {
  const base::FilePath home = base::GetHomeDir();
  if (!home.IsAbsolute()) {
    return base::unexpected(StoreError::kUnavailable);
  }
  auto support = OpenAppData(
      home.AppendASCII("Library").AppendASCII("Application Support"));
  if (!support) {
    return base::unexpected(support.error());
  }
  // A fresh browser can initialize the directory without the Tauri app.
  // Existing installs may already have an owner-readable app-data directory.
  return support->OpenChild(kDesktopAppData, /*create=*/true,
                            /*private_directory=*/false);
}

base::expected<StateDirectory, StoreError>
StateDirectory::OpenAndroidBootstrapSocketDirectory() {
  const auto home = base::GetHomeDir();
  if (!home.IsAbsolute()) {
    return base::unexpected(StoreError::kUnavailable);
  }
  auto support = OpenAppData(
      home.AppendASCII("Library").AppendASCII("Application Support"));
  if (!support) {
    return base::unexpected(support.error());
  }
  auto magican = support->OpenChild("Magican", /*create=*/true,
                                    /*private_directory=*/false);
  if (!magican) {
    return base::unexpected(magican.error());
  }
  return magican->OpenPrivateChild("app-android-owner-v1", /*create=*/true);
}

base::expected<base::ScopedFD, StoreError>
StateDirectory::LockAndroidBootstrapSocket() const {
  return TryExclusiveLock("browser-bootstrap.lock");
}

base::expected<StateDirectory, StoreError> StateDirectory::Duplicate() const {
  base::ScopedFD copy(HANDLE_EINTR(fcntl(directory_.get(), F_DUPFD_CLOEXEC, 0)));
  if (!copy.is_valid()) {
    return base::unexpected(StoreError::kUnavailable);
  }
  return StateDirectory(std::move(copy));
}

base::expected<StateDirectory, StoreError> StateDirectory::OpenPrivateChild(
    std::string_view name,
    bool create) const {
  return OpenChild(name, create, /*private_directory=*/true);
}

base::expected<StateDirectory, StoreError> StateDirectory::OpenChild(
    std::string_view name,
    bool create,
    bool private_directory) const {
  if (!LeafName(name)) {
    return base::unexpected(StoreError::kInvalid);
  }
  const std::string leaf(name);
  if (create &&
      HANDLE_EINTR(mkdirat(directory_.get(), leaf.c_str(), 0700)) != 0 &&
      errno != EEXIST) {
    return base::unexpected(StoreError::kUnavailable);
  }
  base::ScopedFD directory(
      HANDLE_EINTR(openat(directory_.get(), leaf.c_str(), kDirFlags)));
  if (!DirectoryAllowed(directory.get(), private_directory) ||
      (create && !Sync())) {
    return base::unexpected(StoreError::kUnavailable);
  }
  return StateDirectory(std::move(directory));
}

base::expected<std::optional<std::string>, StoreError> StateDirectory::Read(
    std::string_view name,
    size_t limit) const {
  if (!LeafName(name)) {
    return base::unexpected(StoreError::kInvalid);
  }
  const std::string leaf(name);
  base::ScopedFD fd(HANDLE_EINTR(
      openat(directory_.get(), leaf.c_str(), O_RDONLY | kFileFlags)));
  if (!fd.is_valid()) {
    if (errno == ENOENT) {
      return std::nullopt;
    }
    return base::unexpected(StoreError::kUnavailable);
  }
  struct stat info = {};
  if (HANDLE_EINTR(fstat(fd.get(), &info)) != 0 || !StateFile(info) ||
      !OwnershipEnforced(fd.get()) || info.st_size < 0 ||
      static_cast<uint64_t>(info.st_size) > limit) {
    return base::unexpected(StoreError::kInvalid);
  }
  base::File file(std::move(fd));
  std::string bytes(static_cast<size_t>(info.st_size), '\0');
  std::array<uint8_t, 1> extra;
  if ((!bytes.empty() &&
       !file.ReadAtCurrentPosAndCheck(base::as_writable_byte_span(bytes))) ||
      file.ReadAtCurrentPos(extra) != 0u) {
    return base::unexpected(StoreError::kUnavailable);
  }
  return std::optional(std::move(bytes));
}

base::expected<void, StoreError> StateDirectory::Replace(std::string_view name,
                                                         std::string_view bytes,
                                                         size_t limit) const {
  if (!LeafName(name) || bytes.empty() || bytes.size() > limit) {
    return base::unexpected(StoreError::kInvalid);
  }
  const std::string leaf(name);
  if (!OwnershipEnforced(directory_.get()) ||
      !ExistingFileAllowed(directory_.get(), leaf)) {
    return base::unexpected(StoreError::kInvalid);
  }
  const std::string temporary = base::StrCat(
      {".", leaf, ".", base::Uuid::GenerateRandomV4().AsLowercaseString(),
       ".tmp"});
  base::ScopedFD fd(
      HANDLE_EINTR(openat(directory_.get(), temporary.c_str(),
                          O_WRONLY | O_CREAT | O_EXCL | kFileFlags, 0600)));
  if (!fd.is_valid()) {
    return base::unexpected(StoreError::kUnavailable);
  }
  base::File file(std::move(fd));
  if (!file.WriteAtCurrentPosAndCheck(base::as_byte_span(bytes)) ||
      !SyncStable(file.GetPlatformFile()) ||
      HANDLE_EINTR(renameat(directory_.get(), temporary.c_str(),
                            directory_.get(), leaf.c_str())) != 0) {
    unlinkat(directory_.get(), temporary.c_str(), 0);
    return base::unexpected(StoreError::kUnavailable);
  }
  if (!Sync()) {
    return base::unexpected(StoreError::kUnavailable);
  }
  return base::ok();
}

base::expected<base::FilePath, StoreError> StateDirectory::CanonicalPath()
    const {
  std::array<char, PATH_MAX> bytes = {};
  if (HANDLE_EINTR(fcntl(directory_.get(), F_GETPATH, bytes.data())) != 0) {
    return base::unexpected(StoreError::kUnavailable);
  }
  const auto text = base::as_string_view(base::span(bytes));
  const auto trailing_zero = text.find('\0');
  if (trailing_zero == std::string_view::npos) {
    return base::unexpected(StoreError::kInvalid);
  }
  base::FilePath path(text.substr(0, trailing_zero));
  if (!path.IsAbsolute()) {
    return base::unexpected(StoreError::kInvalid);
  }
  // Match Desktop's realpath-based canonicalization for the Keychain account
  // and executable transcript. Confirm the resolved name still names this fd.
  const auto canonical = base::MakeAbsoluteFilePath(path);
  struct stat opened = {};
  struct stat resolved = {};
  if (canonical.empty() ||
      HANDLE_EINTR(fstat(directory_.get(), &opened)) != 0 ||
      HANDLE_EINTR(lstat(canonical.value().c_str(), &resolved)) != 0 ||
      opened.st_dev != resolved.st_dev || opened.st_ino != resolved.st_ino) {
    return base::unexpected(StoreError::kUnavailable);
  }
  return canonical;
}

bool StateDirectory::Sync() const {
  return SyncStable(directory_.get());
}

base::expected<base::ScopedFD, StoreError> StateDirectory::TryExclusiveLock(
    std::string_view name) const {
  if (!LeafName(name)) {
    return base::unexpected(StoreError::kInvalid);
  }
  const std::string leaf(name);
  base::ScopedFD lock(HANDLE_EINTR(openat(
      directory_.get(), leaf.c_str(), O_RDWR | O_CREAT | kFileFlags, 0600)));
  struct stat info = {};
  if (!lock.is_valid() || HANDLE_EINTR(fstat(lock.get(), &info)) != 0 ||
      !StateFile(info) || !OwnershipEnforced(lock.get())) {
    return base::unexpected(StoreError::kUnavailable);
  }
  if (HANDLE_EINTR(flock(lock.get(), LOCK_EX | LOCK_NB)) != 0) {
    return base::unexpected(errno == EWOULDBLOCK ? StoreError::kBusy
                                                 : StoreError::kUnavailable);
  }
  return base::ok(std::move(lock));
}

OwnerStore::OwnerStore(base::ScopedFD lock,
                       StateDirectory app_data,
                       StateDirectory coordination)
    : lock_(std::move(lock)),
      app_data_(std::move(app_data)),
      coordination_(std::move(coordination)) {}

OwnerStore::~OwnerStore() = default;
OwnerStore::OwnerStore(OwnerStore&&) = default;

base::ScopedFD OwnerStore::HoldLease() const {
  return base::ScopedFD(HANDLE_EINTR(fcntl(lock_.get(), F_DUPFD_CLOEXEC, 0)));
}

base::expected<base::ScopedFD, StoreError> StateDirectory::AcquireCuaIoLease(
    base::TimeTicks deadline,
    int wake_fd,
    int cancel_fd) const {
  ScopedCuaIoWaiter waiter;
  std::array<pollfd, 2> wake = {{{wake_fd, POLLIN, 0}, {cancel_fd, POLLIN, 0}}};
  while (base::TimeTicks::Now() < deadline) {
    if (HANDLE_EINTR(poll(wake.data(), wake.size(), 0)) != 0) {
      return base::unexpected(StoreError::kUnavailable);
    }
    if (waiter.IsFirst()) {
      auto lease = TryExclusiveLock(kCuaIoLock);
      if (lease) {
        if (base::TimeTicks::Now() >= deadline) {
          return base::unexpected(StoreError::kBusy);
        }
        if (HANDLE_EINTR(poll(wake.data(), wake.size(), 0)) != 0) {
          return base::unexpected(StoreError::kUnavailable);
        }
        return lease;
      }
      if (lease.error() != StoreError::kBusy) {
        return lease;
      }
    }
    const auto delay = std::clamp(deadline - base::TimeTicks::Now(),
                                  base::TimeDelta(), base::Milliseconds(50));
    if (HANDLE_EINTR(poll(wake.data(), wake.size(),
                          static_cast<int>(delay.InMillisecondsRoundedUp()))) !=
        0) {
      return base::unexpected(StoreError::kUnavailable);
    }
  }
  return base::unexpected(StoreError::kBusy);
}

base::expected<base::ScopedFD, StoreError> OwnerStore::AcquireCuaIoLease(
    base::TimeTicks deadline,
    int wake_fd,
    int cancel_fd) const {
  auto lease = coordination_.AcquireCuaIoLease(deadline, wake_fd, cancel_fd);
  if (!lease) {
    return lease;
  }
  const auto fence = ReadCuaFence(coordination_);
  if (!fence.has_value()) {
    return base::unexpected(fence.error());
  }
  if (*fence && (!CuaDaemonExited(**fence) || !ClearCuaFence(coordination_))) {
    return base::unexpected(StoreError::kBusy);
  }
  return lease;
}

base::expected<StateDirectory, StoreError> OpenDesktopCuaCoordination() {
  auto data = StateDirectory::OpenDesktopAppData();
  if (!data) {
    return base::unexpected(data.error());
  }
  return data->OpenPrivateChild(kOwnerDirectory, /*create=*/true);
}

base::expected<OwnerStore, StoreError> OwnerStore::OpenForBrowser() {
  auto data = StateDirectory::OpenDesktopAppData();
  if (!data) {
    return base::unexpected(data.error());
  }
  return OpenForBrowser(std::move(*data));
}

base::expected<OwnerStore, StoreError> OwnerStore::OpenForBrowser(
    const base::FilePath& app_data) {
  auto data = StateDirectory::OpenAppData(app_data);
  if (!data) {
    return base::unexpected(data.error());
  }
  return OpenForBrowser(std::move(*data));
}

base::expected<OwnerStore, StoreError> OwnerStore::OpenForBrowser(
    StateDirectory app_data) {
  auto coordination = app_data.OpenPrivateChild(kOwnerDirectory);
  if (!coordination) {
    return base::unexpected(coordination.error());
  }
  auto marker = CheckBrowserMarker(*coordination);
  if (!marker) {
    return base::unexpected(marker.error());
  }
  auto lock = coordination->TryExclusiveLock(kOwnerLock);
  if (!lock) {
    return base::unexpected(lock.error());
  }
  marker = CheckBrowserMarker(*coordination);
  if (!marker) {
    return base::unexpected(marker.error());
  }
  return OwnerStore(std::move(*lock), std::move(app_data),
                    std::move(*coordination));
}

}  // namespace magican::apps_owner
