// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_server.h"

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#include "base/test/task_environment.h"
#include "testing/gtest/include/gtest.h"

namespace magican::credential {
namespace {

class UnusedSessions : public SessionSource {
 public:
  base::expected<std::optional<std::string>, std::string> Read(
      std::string_view,
      std::string_view) override {
    return base::ok(std::optional<std::string>());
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
