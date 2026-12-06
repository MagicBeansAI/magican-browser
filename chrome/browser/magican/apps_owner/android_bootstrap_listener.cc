// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_bootstrap_listener.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <optional>
#include <string_view>
#include <utility>

#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/no_destructor.h"
#include "base/posix/eintr_wrapper.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/browser/magican/apps_owner/android_bootstrap_state.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"

namespace magican::apps_owner {
namespace {

constexpr std::string_view kSocketName = "browser-v1.sock";

struct Inode {
  dev_t device;
  ino_t inode;

  bool operator==(const Inode&) const = default;
};

std::optional<Inode> ReadSocketIdentity(const base::FilePath& path,
                                        bool require_private) {
  struct stat info = {};
  if (HANDLE_EINTR(lstat(path.value().c_str(), &info)) != 0 ||
      !S_ISSOCK(info.st_mode) || info.st_uid != geteuid() ||
      info.st_nlink != 1 ||
      (require_private && (info.st_mode & 0777) != 0600)) {
    return std::nullopt;
  }
  return Inode{info.st_dev, info.st_ino};
}

bool ClearStale(const base::FilePath& socket, const sockaddr_un& address) {
  const auto old = ReadSocketIdentity(socket, /*require_private=*/false);
  if (!old) {
    struct stat info = {};
    return HANDLE_EINTR(lstat(socket.value().c_str(), &info)) != 0 &&
           errno == ENOENT;
  }
  base::ScopedFD probe(::socket(AF_UNIX, SOCK_STREAM, 0));
  if (!probe.is_valid() ||
      fcntl(probe.get(), F_SETFL, O_NONBLOCK) != 0 ||
      HANDLE_EINTR(connect(probe.get(),
                           reinterpret_cast<const sockaddr*>(&address),
                           sizeof(address))) == 0 ||
      errno != ECONNREFUSED ||
      ReadSocketIdentity(socket, /*require_private=*/false) != old) {
    return false;
  }
  return HANDLE_EINTR(unlink(socket.value().c_str())) == 0;
}

void Serve(base::ScopedFD wake) {
  const auto directory = StateDirectory::OpenAndroidBootstrapSocketDirectory();
  if (!directory) {
    return;
  }
  const auto lease = directory->LockAndroidBootstrapSocket();
  const auto canonical = directory->CanonicalPath();
  if (!lease || !canonical) {
    return;
  }
  const auto path = canonical->AppendASCII(kSocketName);
  sockaddr_un address = {};
  address.sun_family = AF_UNIX;
  if (path.value().size() >= sizeof(address.sun_path)) {
    return;
  }
  base::span(address.sun_path).copy_prefix_from(base::span(path.value()));
  base::ScopedFD listener(socket(AF_UNIX, SOCK_STREAM, 0));
  if (!listener.is_valid() || fcntl(listener.get(), F_SETFD, FD_CLOEXEC) != 0 ||
      fcntl(listener.get(), F_SETFL, O_NONBLOCK) != 0 ||
      !ClearStale(path, address) ||
      bind(listener.get(), reinterpret_cast<const sockaddr*>(&address),
           sizeof(address)) != 0) {
    return;
  }
  const auto bound = ReadSocketIdentity(path, /*require_private=*/false);
  if (!bound) {
    return;
  }
  base::ScopedClosureRunner unlink_if_current(base::BindOnce(
      [](const base::FilePath& path, Inode bound) {
        if (ReadSocketIdentity(path, /*require_private=*/false) == bound) {
          unlink(path.value().c_str());
        }
      },
      path, *bound));
  if (!base::SetPosixFilePermissions(path, 0600) ||
      ReadSocketIdentity(path, /*require_private=*/true) != bound ||
      listen(listener.get(), 2) != 0) {
    return;
  }

  while (true) {
    std::array<pollfd, 2> fds = {
        {{listener.get(), POLLIN, 0}, {wake.get(), POLLIN, 0}}};
    if (HANDLE_EINTR(poll(fds.data(), fds.size(), -1)) < 0 ||
        fds[1].revents || !(fds[0].revents & POLLIN) ||
        directory->CanonicalPath() != canonical ||
        ReadSocketIdentity(path, /*require_private=*/true) != bound) {
      return;
    }
    base::ScopedFD connection(
        HANDLE_EINTR(accept(listener.get(), nullptr, nullptr)));
    if (connection.is_valid() &&
        fcntl(connection.get(), F_SETFD, FD_CLOEXEC) == 0) {
      ServeAndroidBootstrap(connection.get());
    }
  }
}

}  // namespace

void MaybeStartAndroidBootstrapListener() {
  static base::NoDestructor<base::CallbackListSubscription> termination;
  static bool started = false;
  if (started) {
    return;
  }
  base::ScopedFD wake_read;
  base::ScopedFD wake_write;
  if (!base::CreatePipe(&wake_read, &wake_write, /*non_blocking=*/true) ||
      !base::ThreadPool::PostTask(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
          base::BindOnce(&Serve, std::move(wake_read)))) {
    return;
  }
  *termination = browser_shutdown::AddAppTerminatingCallback(base::BindOnce(
      [](base::ScopedFD fd) { fd.reset(); }, std::move(wake_write)));
  started = true;
}

}  // namespace magican::apps_owner
