// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/android_bootstrap_channel.h"

#include <Security/Security.h>
#include <bsm/libbsm.h>
#include <poll.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>

#include "base/apple/scoped_cftyperef.h"
#include "base/containers/span.h"
#include "base/mac/process_requirement.h"
#include "base/numerics/byte_conversions.h"

namespace magican::apps_owner {
namespace {

constexpr size_t kMaxFrame = 64 * 1024;
constexpr SecCSFlags kLiveValidationFlags =
    static_cast<SecCSFlags>(kSecCSStrictValidate) |
    static_cast<SecCSFlags>(kSecCSNoNetworkAccess);
constexpr SecCSFlags kStaticValidationFlags =
    kLiveValidationFlags | static_cast<SecCSFlags>(kSecCSCheckNestedCode);
using base::apple::ScopedCFTypeRef;

bool Await(int socket, short events, base::TimeTicks deadline) {
  pollfd fd{socket, events, 0};
  while (true) {
    const auto left = deadline - base::TimeTicks::Now();
    if (!left.is_positive()) {
      return false;
    }
    const auto timeout = static_cast<int>(
        std::min<int64_t>(left.InMillisecondsRoundedUp(), INT_MAX));
    const int result = poll(&fd, 1, timeout);
    if (result < 0 && errno == EINTR) {
      continue;
    }
    return result == 1 && (fd.revents & events) != 0 &&
           base::TimeTicks::Now() < deadline;
  }
}

bool ReadExact(int socket,
               base::span<uint8_t> rest,
               base::TimeTicks deadline) {
  while (!rest.empty() && Await(socket, POLLIN, deadline)) {
    const auto size = recv(socket, rest.data(), rest.size(), MSG_DONTWAIT);
    if (size < 0 && (errno == EINTR || errno == EAGAIN)) {
      continue;
    }
    if (size <= 0) {
      return false;
    }
    rest = rest.subspan(static_cast<size_t>(size));
  }
  return rest.empty();
}

bool WriteExact(int socket,
                base::span<const uint8_t> rest,
                base::TimeTicks deadline) {
  while (!rest.empty() && Await(socket, POLLOUT, deadline)) {
    const auto size = send(socket, rest.data(), rest.size(), MSG_DONTWAIT);
    if (size < 0 && (errno == EINTR || errno == EAGAIN)) {
      continue;
    }
    if (size <= 0) {
      return false;
    }
    rest = rest.subspan(static_cast<size_t>(size));
  }
  return rest.empty();
}

}  // namespace

bool VerifySignedMagicianSocketPeer(int socket) {
  uid_t uid = 0;
  gid_t gid = 0;
  pid_t pid = 0;
  socklen_t length = sizeof(pid);
  if (getpeereid(socket, &uid, &gid) != 0 || uid != geteuid() ||
      getsockopt(socket, SOL_LOCAL, LOCAL_PEERPID, &pid, &length) != 0 ||
      length != sizeof(pid) || pid <= 1) {
    return false;
  }
  audit_token_t token = {};
  length = sizeof(token);
  if (getsockopt(socket, SOL_LOCAL, LOCAL_PEERTOKEN, &token, &length) != 0 ||
      length != sizeof(token) || token.val[1] != uid ||
      token.val[5] != static_cast<unsigned int>(pid)) {
    return false;
  }
  const auto same_team = base::mac::ProcessRequirement::Builder()
                             .Identifier("com.magicbeans.magician")
                             .SignedWithSameIdentity()
                             .Build();
  if (!same_team) {
    return false;
  }
  const auto requirement = same_team->AsSecRequirement();
  if (!requirement) {
    return false;
  }
  const auto token_bytes = base::byte_span_from_ref(token);
  ScopedCFTypeRef<CFDataRef> token_data(CFDataCreate(
      nullptr, token_bytes.data(), static_cast<CFIndex>(token_bytes.size())));
  if (!token_data) {
    return false;
  }
  std::array<const void*, 1> keys = {kSecGuestAttributeAudit};
  std::array<const void*, 1> values = {token_data.get()};
  ScopedCFTypeRef<CFDictionaryRef> attributes(CFDictionaryCreate(
      nullptr, keys.data(), values.data(), static_cast<CFIndex>(keys.size()),
      &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
  ScopedCFTypeRef<SecCodeRef> live;
  ScopedCFTypeRef<SecStaticCodeRef> image;
  return attributes &&
         SecCodeCopyGuestWithAttributes(nullptr, attributes.get(),
                                        kSecCSDefaultFlags,
                                        live.InitializeInto()) == errSecSuccess &&
         SecCodeCheckValidity(live.get(), kLiveValidationFlags,
                              requirement.get()) == errSecSuccess &&
         SecCodeCopyStaticCode(live.get(), kSecCSDefaultFlags,
                               image.InitializeInto()) == errSecSuccess &&
         SecStaticCodeCheckValidity(image.get(), kStaticValidationFlags,
                                    requirement.get()) == errSecSuccess;
}

std::optional<std::string> ReadAndroidBootstrapFrame(int socket,
                                                     base::TimeTicks deadline) {
  std::array<uint8_t, 4> header;
  if (!ReadExact(socket, header, deadline)) {
    return std::nullopt;
  }
  const auto length = base::U32FromBigEndian(header);
  if (!length || length > kMaxFrame) {
    return std::nullopt;
  }
  std::string body(length, '\0');
  if (!ReadExact(socket, base::as_writable_byte_span(body), deadline)) {
    return std::nullopt;
  }
  return body;
}

bool WriteAndroidBootstrapFrame(int socket,
                                std::string_view payload,
                                base::TimeTicks deadline) {
  constexpr int kNoSigPipe = 1;
  if (payload.empty() || payload.size() > kMaxFrame ||
      setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &kNoSigPipe,
                 sizeof(kNoSigPipe)) != 0) {
    return false;
  }
  const auto header =
      base::U32ToBigEndian(static_cast<uint32_t>(payload.size()));
  return WriteExact(socket, header, deadline) &&
         WriteExact(socket, base::as_byte_span(payload), deadline);
}

}  // namespace magican::apps_owner
