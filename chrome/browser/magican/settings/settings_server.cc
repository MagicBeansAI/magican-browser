// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings/settings_server.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/base_paths.h"
#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/path_service.h"
#include "base/posix/eintr_wrapper.h"
#include "base/threading/platform_thread.h"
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
  size_t sent = 0;
  while (sent < data.size()) {
#if defined(MSG_NOSIGNAL)
    constexpr int kFlags = MSG_NOSIGNAL;
#else
    constexpr int kFlags = 0;
#endif
    const ssize_t n = HANDLE_EINTR(
        send(fd, data.data() + sent, data.size() - sent, kFlags));
    if (n <= 0) {
      return false;
    }
    sent += static_cast<size_t>(n);
  }
  return true;
}

bool SendFrame(int fd, std::string_view payload) {
  if (payload.size() > kMaxSettingsFrameBytes) {
    return false;
  }
  const uint32_t length = static_cast<uint32_t>(payload.size());
  char prefix[sizeof(uint32_t)];
  prefix[0] = static_cast<char>(length & 0xff);
  prefix[1] = static_cast<char>((length >> 8) & 0xff);
  prefix[2] = static_cast<char>((length >> 16) & 0xff);
  prefix[3] = static_cast<char>((length >> 24) & 0xff);
  return SendAll(fd, std::string_view(prefix, sizeof(prefix))) &&
         SendAll(fd, payload);
}

// True when the peer closed. False on timeout or a read past the cap.
// `out` still holds what was read.
bool ReadToEnd(int fd, std::string* out) {
  char buf[8192];
  while (out->size() <= kMaxSettingsFrameBytes + sizeof(uint32_t)) {
    const ssize_t n = HANDLE_EINTR(read(fd, buf, sizeof(buf)));
    if (n == 0) {
      return true;
    }
    if (n < 0) {
      return false;
    }
    out->append(buf, static_cast<size_t>(n));
    if (out->size() > kMaxSettingsFrameBytes + sizeof(uint32_t)) {
      return false;
    }
  }
  return false;
}

}  // namespace

SettingsServer::SettingsServer(base::FilePath socket_path,
                               base::FilePath config_path)
    : socket_path_(std::move(socket_path)),
      config_path_(std::move(config_path)) {}

SettingsServer::~SettingsServer() {
  stop_.store(true);
  if (listen_fd_.is_valid()) {
    shutdown(listen_fd_.get(), SHUT_RDWR);
  }
  if (thread_) {
    thread_->Join();
    thread_.reset();
  }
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
  server->thread_ = std::make_unique<base::DelegateSimpleThread>(
      server.get(), "MagicianSettings");
  server->thread_->Start();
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

void SettingsServer::Run() {
  while (!stop_.load()) {
    base::ScopedFD client(HANDLE_EINTR(
        accept(listen_fd_.get(), nullptr, nullptr)));
    if (!client.is_valid()) {
      if (stop_.load()) {
        break;
      }
      base::PlatformThread::Sleep(base::Milliseconds(20));
      continue;
    }
    // Uid is checked inside Serve before any read.
    Serve(std::move(client));
  }
}

void SettingsServer::Serve(base::ScopedFD client) {
  // Uid before any read. A failed check is closed with no reply.
  if (!PeerIsOwner(client.get())) {
    return;
  }
  fcntl(client.get(), F_SETFD, FD_CLOEXEC);
  ArmSocket(client.get());
  std::string bytes;
  const bool closed = ReadToEnd(client.get(), &bytes);
  if (bytes.size() > kMaxSettingsFrameBytes + sizeof(uint32_t)) {
    SendFrame(client.get(), ErrorJson(DocumentErrorText(DocumentError::kTooLarge)));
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

  std::string json;
  {
    base::AutoLock guard(lock_);
    base::expected<std::string, DocumentError> current =
        ReadConfigFile(config_path_);
    if (!current.has_value()) {
      json = ErrorJson(DocumentErrorText(current.error()));
    } else {
      SettingsResponse response = RespondToSettingsRequest(
          *current, frame.payload, InstalledSpeechHelper());
      if (response.json.size() > kMaxSettingsFrameBytes) {
        json = ErrorJson(DocumentErrorText(DocumentError::kTooLarge));
      } else if (response.write &&
                 !WriteConfigFile(config_path_, response.document)) {
        json = ErrorJson(DocumentErrorText(DocumentError::kIo));
      } else {
        json = std::move(response.json);
      }
    }
  }
  SendFrame(client.get(), json);
}

}  // namespace magican::settings
