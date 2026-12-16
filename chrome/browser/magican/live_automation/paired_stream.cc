// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/paired_stream.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>

#include "build/build_config.h"

namespace magican::live_automation {

PairedStream::PairedStream(int fd) {
  sockaddr_un peer = {};
  socklen_t length = sizeof(peer);
  int type = 0;
  socklen_t size = sizeof(type);
  if (getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &length) ||
      peer.sun_family != AF_UNIX || peer.sun_path[0] ||
      getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &size) ||
      type != SOCK_STREAM || fcntl(fd, F_SETFD, FD_CLOEXEC)) {
    return;
  }
#if BUILDFLAG(IS_MAC)
  uid_t uid = 0;
  gid_t gid = 0;
  const int on = 1;
  if (getpeereid(fd, &uid, &gid) || uid != geteuid() ||
      setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on))) {
    return;
  }
#else
  struct ucred cred = {};
  size = sizeof(cred);
  if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &size) ||
      cred.uid != geteuid() || cred.pid != getppid()) {
    return;
  }
#endif
  fd_ = fd;
}

PairedStream::~PairedStream() {
  Close();
}

void PairedStream::Close() {
  if (open()) {
    shutdown(fd_, SHUT_RDWR);
    fd_ = -1;
    pending_.clear();
  }
}

bool PairedStream::Quiet() const {
  char byte;
  return open() && pending_.empty() &&
         recv(fd_, &byte, 1, MSG_PEEK | MSG_DONTWAIT) < 0 &&
         (errno == EAGAIN || errno == EWOULDBLOCK);
}

bool PairedStream::Send(std::string frame) {
  if (!open() || frame.empty() || frame.size() > kLimit ||
      frame.find('\0') != std::string::npos) {
    Close();
    return false;
  }
  frame.push_back('\0');
  int flags = MSG_DONTWAIT;
#if BUILDFLAG(IS_LINUX)
  flags |= MSG_NOSIGNAL;
#endif
  if (send(fd_, frame.data(), frame.size(), flags) !=
      static_cast<ssize_t>(frame.size())) {
    Close();
    return false;
  }
  return true;
}

std::optional<std::string> PairedStream::Read() {
  if (!open()) {
    return std::nullopt;
  }
  auto end = pending_.find('\0');
  if (end == std::string::npos) {
    std::array<char, kLimit + 1> bytes;
    const ssize_t count = recv(fd_, bytes.data(), bytes.size() - pending_.size(),
                               MSG_DONTWAIT);
    if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK ||
                      errno == EINTR)) {
      return std::nullopt;
    }
    if (count <= 0) {
      Close();
      return std::nullopt;
    }
    pending_.append(bytes.data(), static_cast<size_t>(count));
    end = pending_.find('\0');
    if (end == std::string::npos) {
      if (pending_.size() > kLimit) {
        Close();
      }
      return std::nullopt;
    }
  }
  if (!end) {
    Close();
    return std::nullopt;
  }
  auto message = pending_.substr(0, end);
  pending_.erase(0, end + 1);
  return message;
}

}  // namespace magican::live_automation
