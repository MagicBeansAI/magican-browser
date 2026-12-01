// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings/settings_server.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/base_paths.h"
#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/numerics/byte_conversions.h"
#include "base/path_service.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/string_view_util.h"
#include "base/synchronization/lock.h"
#include "base/task/thread_pool.h"
#include "base/threading/platform_thread.h"
#include "base/threading/thread.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/settings/settings_store.h"

namespace magican::settings {

namespace {

constexpr int kListenBacklog = 4;
constexpr int kIoTimeoutSeconds = 15;

base::FilePath InstalledSpeechHelper() {
  base::FilePath exe_dir;
  if (!base::PathService::Get(base::DIR_EXE, &exe_dir)) {
    return base::FilePath();
  }
  base::FilePath helper = exe_dir.Append("magician-macos-speech-helper.bin");
  if (!base::PathExists(helper)) {
    return base::FilePath();
  }
  return helper;
}

std::string ErrorJson(std::string_view error) {
  base::DictValue dict;
  dict.Set("ok", false);
  dict.Set("error", error);
  std::optional<std::string> json = base::WriteJsonWithOptions(
      dict, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
  if (!json) {
    return "{\"ok\":false,\"error\":\"settings document is malformed\"}";
  }
  return *json;
}

bool FillAddress(const base::FilePath& path, sockaddr_un& address) {
  address = {};
  address.sun_family = AF_UNIX;
  const std::string& value = path.value();
  if (value.empty() || value.size() >= sizeof(address.sun_path)) {
    return false;
  }
  base::span(address.sun_path).copy_prefix_from(base::span(value));
  return true;
}

// `run` is created 0700. An existing directory must be a real directory
// (not a symlink) owned by this user with no group or other bits. The
// parent Application Support directory is not required to be 0700.
bool PrepareRunDirectory(const base::FilePath& dir) {
  if (mkdir(dir.value().c_str(), 0700) != 0 && errno != EEXIST) {
    PLOG(ERROR) << "magican settings: cannot create the socket directory";
    return false;
  }
  struct stat info = {};
  if (lstat(dir.value().c_str(), &info) != 0 || !S_ISDIR(info.st_mode) ||
      info.st_uid != geteuid() || (info.st_mode & 077) != 0) {
    LOG(ERROR) << "magican settings: the socket directory must be mode 0700 "
                  "and owned by this user";
    return false;
  }
  return true;
}

bool ClearStaleSocket(const base::FilePath& path, const sockaddr_un& address) {
  struct stat info = {};
  if (lstat(path.value().c_str(), &info) != 0) {
    return errno == ENOENT;
  }
  if (!S_ISSOCK(info.st_mode) || info.st_uid != geteuid()) {
    LOG(ERROR) << "magican settings: the socket path exists and is not ours";
    return false;
  }
  base::ScopedFD probe(socket(AF_UNIX, SOCK_STREAM, 0));
  if (probe.is_valid() &&
      HANDLE_EINTR(connect(probe.get(),
                           reinterpret_cast<const sockaddr*>(&address),
                           sizeof(address))) == 0) {
    LOG(ERROR) << "magican settings: another process is already listening";
    return false;
  }
  return unlink(path.value().c_str()) == 0 || errno == ENOENT;
}

bool PeerIsOwner(int fd) {
#if BUILDFLAG(IS_APPLE)
  uid_t uid = 0;
  gid_t gid = 0;
  if (getpeereid(fd, &uid, &gid) != 0) {
    return false;
  }
  return uid == geteuid();
#elif BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_CHROMEOS)
  struct ucred cred = {};
  socklen_t len = sizeof(cred);
  if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0) {
    return false;
  }
  return cred.uid == geteuid();
#else
  (void)fd;
  return false;
#endif
}

void ArmSocket(int fd) {
  const int one = 1;
#if defined(SO_NOSIGPIPE)
  setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#else
  (void)one;
#endif
  struct timeval tv;
  tv.tv_sec = kIoTimeoutSeconds;
  tv.tv_usec = 0;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

bool SendAll(int fd, std::string_view data) {
  base::span<const char> rest(data);
  while (!rest.empty()) {
#if defined(MSG_NOSIGNAL)
    constexpr int kFlags = MSG_NOSIGNAL;
#else
    constexpr int kFlags = 0;
#endif
    const ssize_t n =
        HANDLE_EINTR(send(fd, rest.data(), rest.size(), kFlags));
    if (n <= 0) {
      return false;
    }
    rest = rest.subspan(static_cast<size_t>(n));
  }
  return true;
}

bool SendFrame(int fd, std::string_view payload) {
  if (payload.size() > kMaxSettingsFrameBytes) {
    return false;
  }
  const std::array<uint8_t, sizeof(uint32_t)> prefix =
      base::U32ToLittleEndian(static_cast<uint32_t>(payload.size()));
  // as_string_view() is lifetime-bound to its span, so the span has to
  // outlive the call. It views `prefix`, which does.
  const auto prefix_chars = base::as_chars(base::span(prefix));
  return SendAll(fd, base::as_string_view(prefix_chars)) &&
         SendAll(fd, payload);
}

// True when the peer closed. False on timeout or a read past the cap.
// `out` still holds what was read.
bool ReadToEnd(int fd, std::string* out) {
  std::array<char, 8192> storage;
  const base::span<char> buf(storage);
  while (out->size() <= kMaxSettingsFrameBytes + sizeof(uint32_t)) {
    const ssize_t n = HANDLE_EINTR(read(fd, buf.data(), buf.size()));
    if (n == 0) {
      return true;
    }
    if (n < 0) {
      return false;
    }
    out->append(base::as_string_view(buf.first(static_cast<size_t>(n))));
    if (out->size() > kMaxSettingsFrameBytes + sizeof(uint32_t)) {
      return false;
    }
  }
  return false;
}

// Joins the accept thread off the UI thread. The UI thread disallows base
// sync primitives after startup, and PlatformThread::Join uses one.
void DeleteThreadSoon(std::unique_ptr<base::Thread> thread) {
  if (!thread) {
    return;
  }
  base::ThreadPool::CreateSequencedTaskRunner(
      {base::MayBlock(), base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN,
       base::WithBaseSyncPrimitives(), base::TaskPriority::BEST_EFFORT})
      ->DeleteSoon(FROM_HERE, std::move(thread));
}

// Owned by the accept thread. The SettingsServer destructor only writes the
// wake byte and unlinks the path; it does not touch this state.
struct AcceptState {
  base::ScopedFD listen_fd;
  base::ScopedFD wake_read;
  base::FilePath config_path;
};

void Serve(base::ScopedFD client, const base::FilePath& config_path) {
  // Uid before any read. A failed check is closed with no reply.
  if (!PeerIsOwner(client.get())) {
    return;
  }
  fcntl(client.get(), F_SETFD, FD_CLOEXEC);
  ArmSocket(client.get());
  std::string bytes;
  const bool closed = ReadToEnd(client.get(), &bytes);
  if (bytes.size() > kMaxSettingsFrameBytes + sizeof(uint32_t)) {
    SendFrame(client.get(),
              ErrorJson(DocumentErrorText(DocumentError::kTooLarge)));
    return;
  }
  if (!closed) {
    return;
  }
  const SettingsFrame frame = ParseSettingsFrame(bytes);
  if (frame.status != FrameStatus::kOk) {
    SendFrame(client.get(), ErrorJson(FrameStatusText(frame.status)));
    return;
  }

  SendFrame(client.get(),
            HandleSettingsServiceRequest(config_path, frame.payload));
}

void AcceptLoop(std::unique_ptr<AcceptState> state) {
  while (true) {
    std::array<pollfd, 2> fds = {{
        {state->listen_fd.get(), POLLIN, 0},
        {state->wake_read.get(), POLLIN, 0},
    }};
    if (HANDLE_EINTR(poll(fds.data(), fds.size(), -1)) < 0) {
      PLOG(ERROR) << "magican settings: poll";
      return;
    }
    if (fds[1].revents) {
      return;
    }
    // POLLIN and POLLHUP are not exclusive. A readable listen socket still
    // has a client; only a dead socket with nothing to accept should stop
    // the loop.
    if (!(fds[0].revents & POLLIN)) {
      if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
        LOG(ERROR) << "magican settings: listen socket";
        return;
      }
      continue;
    }
    base::ScopedFD client(HANDLE_EINTR(
        accept(state->listen_fd.get(), nullptr, nullptr)));
    if (!client.is_valid()) {
      // POLLIN said a client was waiting. A spurious failure should not
      // spin the core; the old accept loop waited 20ms too.
      base::PlatformThread::Sleep(base::Milliseconds(20));
      continue;
    }
    Serve(std::move(client), state->config_path);
  }
}

}  // namespace

std::string HandleSettingsServiceRequest(const base::FilePath& config_path,
                                         std::string_view payload) {
  if (!config_path.IsAbsolute()) {
    return ErrorJson(DocumentErrorText(DocumentError::kIo));
  }
  if (payload.size() > kMaxSettingsFrameBytes) {
    return ErrorJson(DocumentErrorText(DocumentError::kTooLarge));
  }
  // The in-process WebUI and the existing Unix listener share this writer.
  static base::NoDestructor<base::Lock> lock;
  base::AutoLock guard(*lock);
  const auto current = ReadConfigFile(config_path);
  if (!current) {
    return ErrorJson(DocumentErrorText(current.error()));
  }
  auto response =
      RespondToSettingsRequest(*current, payload, InstalledSpeechHelper());
  if (response.json.size() > kMaxSettingsFrameBytes) {
    return ErrorJson(DocumentErrorText(DocumentError::kTooLarge));
  }
  if (response.write && !WriteConfigFile(config_path, response.document)) {
    return ErrorJson(DocumentErrorText(DocumentError::kIo));
  }
  return std::move(response.json);
}

SettingsServer::SettingsServer(base::FilePath socket_path,
                               base::FilePath config_path)
    : socket_path_(std::move(socket_path)),
      config_path_(std::move(config_path)) {}

SettingsServer::~SettingsServer() {
  // A byte in the pipe unblocks poll(). shutdown() on the listen socket
  // does not, on macOS. Join runs on the pool: the UI thread cannot join.
  if (wake_write_.is_valid()) {
    const char byte = 0;
    const ssize_t wrote = HANDLE_EINTR(write(wake_write_.get(), &byte, 1));
    (void)wrote;
  }
  // Join is posted, not done here. wake_write_ is closed when this
  // destructor finishes, and that close is a second wake (POLLHUP) if the
  // byte was not enough.
  DeleteThreadSoon(std::move(thread_));
  if (bound_) {
    unlink(socket_path_.value().c_str());
  }
}

std::unique_ptr<SettingsServer> SettingsServer::Start(
    const base::FilePath& socket_path,
    const base::FilePath& config_path) {
  // make_unique cannot call the private constructor.
  std::unique_ptr<SettingsServer> server(
      new SettingsServer(socket_path, config_path));
  if (!server->Listen()) {
    return nullptr;
  }
  int pipe_fds[2] = {-1, -1};
  if (pipe(pipe_fds) != 0) {
    PLOG(ERROR) << "magican settings: wake pipe";
    return nullptr;
  }
  auto state = std::make_unique<AcceptState>();
  state->listen_fd = std::move(server->listen_fd_);
  state->wake_read.reset(pipe_fds[0]);
  state->config_path = server->config_path_;
  server->wake_write_.reset(pipe_fds[1]);
  fcntl(server->wake_write_.get(), F_SETFD, FD_CLOEXEC);
  fcntl(state->wake_read.get(), F_SETFD, FD_CLOEXEC);

  server->thread_ = std::make_unique<base::Thread>("MagicianSettingsAccept");
  if (!server->thread_->Start()) {
    // Drop the write end before the read end is destroyed with `state`,
    // so the destructor does not write to a closed pipe.
    server->thread_.reset();
    server->wake_write_.reset();
    return nullptr;
  }
  server->thread_->task_runner()->PostTask(
      FROM_HERE, base::BindOnce(&AcceptLoop, std::move(state)));
  LOG(INFO) << "magican settings: listening on " << socket_path;
  return server;
}

bool SettingsServer::Listen() {
  sockaddr_un address;
  if (!FillAddress(socket_path_, address)) {
    LOG(ERROR) << "magican settings: socket path is too long";
    return false;
  }
  // The support directory may be 0755. Only `run` is 0700.
  if (!base::CreateDirectory(socket_path_.DirName().DirName()) ||
      !PrepareRunDirectory(socket_path_.DirName()) ||
      !ClearStaleSocket(socket_path_, address)) {
    return false;
  }
  listen_fd_.reset(socket(AF_UNIX, SOCK_STREAM, 0));
  if (!listen_fd_.is_valid()) {
    PLOG(ERROR) << "magican settings: socket";
    return false;
  }
  fcntl(listen_fd_.get(), F_SETFD, FD_CLOEXEC);
  if (bind(listen_fd_.get(), reinterpret_cast<const sockaddr*>(&address),
           sizeof(address)) != 0) {
    PLOG(ERROR) << "magican settings: bind";
    listen_fd_.reset();
    return false;
  }
  bound_ = true;
  if (chmod(socket_path_.value().c_str(), 0600) != 0 ||
      listen(listen_fd_.get(), kListenBacklog) != 0) {
    PLOG(ERROR) << "magican settings: listen";
    unlink(socket_path_.value().c_str());
    bound_ = false;
    listen_fd_.reset();
    return false;
  }
  return true;
}

}  // namespace magican::settings
