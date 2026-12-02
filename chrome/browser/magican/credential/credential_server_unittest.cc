// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_server.h"

#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#include "base/test/task_environment.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::credential {
namespace {

class UnusedSessions : public SessionSource {
 public:
  base::expected<std::optional<std::string>, std::string> Read(
      std::string_view,
      std::string_view) override {
    return base::ok(std::optional<std::string>());
  }
  base::expected<std::optional<std::string>, std::string> Authorize(
      std::string_view,
      std::string_view) override {
    return base::unexpected(std::string(kAuthorizationRequired));
  }
};

class UnusedTransport : public FetchTransport {
 public:
  base::expected<InboundHttp, std::string> Send(
      const OutboundHttp&) override {
    return base::unexpected(std::string("unused"));
  }
};

class UnusedTcc : public TccStatusSource {
 public:
  TccStatuses Read() override { return {}; }
};

base::FilePath ShortRoot() {
  // sun_path is 104 bytes. A ScopedTempDir under /var/folders does not fit.
  static int seq = 0;
  return base::FilePath("/tmp").Append("g2cred-" + std::to_string(getpid()) +
                                       "-" + std::to_string(++seq));
}

struct TempRoot {
  explicit TempRoot(base::FilePath root) : path(std::move(root)) {
    base::DeletePathRecursively(path);
  }
  ~TempRoot() { base::DeletePathRecursively(path); }
  const base::FilePath path;
};

bool ConnectUnix(const base::FilePath& path) {
  sockaddr_un address = {};
  address.sun_family = AF_UNIX;
  const std::string& value = path.value();
  if (value.size() >= sizeof(address.sun_path)) {
    return false;
  }
  base::span(address.sun_path).copy_prefix_from(base::span(value));
  base::ScopedFD fd(socket(AF_UNIX, SOCK_STREAM, 0));
  if (!fd.is_valid()) {
    return false;
  }
  return HANDLE_EINTR(connect(fd.get(),
                              reinterpret_cast<const sockaddr*>(&address),
                              sizeof(address))) == 0;
}

TEST(MagicanCredentialServer, FullDiskPreflightDoesNotOpenAPath) {
  EXPECT_EQ("granted", FullDiskWordForPreflight(0));
  EXPECT_EQ("missing", FullDiskWordForPreflight(1));
  EXPECT_EQ("unknown", FullDiskWordForPreflight(2));
  EXPECT_EQ("unknown", FullDiskWordForPreflight(-1));
}

TEST(MagicanCredentialServer, AdmitsTheThreeCredentialPeersOnly) {
  const std::vector<std::string> ids = AdmittedCredentialPeerIdentifiers();
  ASSERT_EQ(ids.size(), 3u);
  EXPECT_EQ(ids[0], "com.magicbeans.magician");
  EXPECT_EQ(ids[1], "ai.magicbeans.magican.desktop");
  EXPECT_EQ(ids[2], "ai.magicbeans.magican.desktop-helper");
  for (const std::string& id : ids) {
    EXPECT_NE(id, "agent-browser");
  }
}

TEST(MagicanCredentialServer, AdmitsOnlyDaemonAndDesktopToTypedApps) {
  EXPECT_EQ(AdmittedAppsPeerIdentifiers(),
            (std::vector<std::string>{"com.magicbeans.magician",
                                      "ai.magicbeans.magican.desktop"}));
}

TEST(MagicanCredentialServer, RefusesAnUnverifiedPeerWithoutAReply) {
  base::test::TaskEnvironment environment(
      base::test::TaskEnvironment::ThreadPoolExecutionMode::QUEUED);
  const TempRoot root(ShortRoot());
  const base::FilePath socket_path =
      root.path.Append("run").Append("credential.sock");
  std::unique_ptr<CredentialServer> server = CredentialServer::Start(
      socket_path, std::make_unique<UnusedSessions>(),
      std::make_unique<UnusedTransport>(), std::make_unique<UnusedTcc>());
  ASSERT_TRUE(server);

  sockaddr_un address = {};
  address.sun_family = AF_UNIX;
  ASSERT_LT(socket_path.value().size(), sizeof(address.sun_path));
  base::span(address.sun_path).copy_prefix_from(base::span(socket_path.value()));
  base::ScopedFD fd(socket(AF_UNIX, SOCK_STREAM, 0));
  ASSERT_TRUE(fd.is_valid());
  ASSERT_EQ(HANDLE_EINTR(connect(fd.get(),
                                reinterpret_cast<const sockaddr*>(&address),
                                sizeof(address))),
            0);
  const std::string payload = R"({"op":"status"})";
  std::array<char, 64> frame = {};
  base::span(frame)[0] = static_cast<char>(payload.size());
  base::span(frame).subspan(4).copy_prefix_from(base::span(payload));
  const ssize_t wrote =
      HANDLE_EINTR(write(fd.get(), frame.data(), 4 + payload.size()));
  EXPECT_TRUE(wrote == static_cast<ssize_t>(4 + payload.size()) ||
              (wrote < 0 && errno == EPIPE));
  struct timeval tv;
  tv.tv_sec = 2;
  tv.tv_usec = 0;
  setsockopt(fd.get(), SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  std::array<char, 8> reply = {};
  const ssize_t read_n =
      HANDLE_EINTR(read(fd.get(), reply.data(), reply.size()));
  EXPECT_EQ(read_n, 0);

  server.reset();
  environment.RunUntilIdle();
}

TEST(MagicanCredentialServer, DestructorWakesTheAcceptThread) {
  base::test::TaskEnvironment environment(
      base::test::TaskEnvironment::ThreadPoolExecutionMode::QUEUED);
  const TempRoot root(ShortRoot());
  const base::FilePath socket_path =
      root.path.Append("run").Append("credential.sock");

  std::unique_ptr<CredentialServer> server = CredentialServer::Start(
      socket_path, std::make_unique<UnusedSessions>(),
      std::make_unique<UnusedTransport>(), std::make_unique<UnusedTcc>());
  ASSERT_TRUE(server);
  EXPECT_TRUE(ConnectUnix(socket_path));

  // Must return without joining the accept thread on this thread.
  server.reset();
  EXPECT_FALSE(base::PathExists(socket_path));

  // The pool task joins the accept thread. It hangs if the wake pipe did
  // not unblock poll().
  environment.RunUntilIdle();
}

}  // namespace
}  // namespace magican::credential
