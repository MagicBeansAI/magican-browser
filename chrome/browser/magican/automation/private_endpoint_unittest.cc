// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/private_endpoint.h"

#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/posix/eintr_wrapper.h"
#include "base/run_loop.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/threading/thread_restrictions.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::automation {
namespace {

class MagicanPrivateEndpointTest : public testing::Test {
 protected:
  void SetUp() override {
    int fds[2];
    ASSERT_EQ(0, socketpair(AF_UNIX, SOCK_STREAM, 0, fds));
    server_end_.reset(fds[0]);
    endpoint_ = CreatePrivateEndpoint(base::ScopedFD(fds[1]));
    ASSERT_TRUE(endpoint_);
  }

  // Reads from the server end until `count` NUL-terminated messages came.
  std::vector<std::string> ReadServer(size_t count) {
    base::ScopedAllowBlockingForTesting allow_blocking;
    std::vector<std::string> messages;
    std::string pending;
    std::array<char, 256> buffer;
    while (messages.size() < count) {
      const ssize_t n = HANDLE_EINTR(
          read(server_end_.get(), buffer.data(), buffer.size()));
      if (n <= 0) {
        break;
      }
      for (char byte : base::span(buffer).first(static_cast<size_t>(n))) {
        if (byte == '\0') {
          messages.push_back(pending);
          pending.clear();
        } else {
          pending.push_back(byte);
        }
      }
    }
    return messages;
  }

  void WriteServer(std::string_view bytes) {
    base::ScopedAllowBlockingForTesting allow_blocking;
    ASSERT_EQ(static_cast<ssize_t>(bytes.size()),
              HANDLE_EINTR(write(server_end_.get(), bytes.data(),
                                 bytes.size())));
  }

  base::test::TaskEnvironment task_environment_;
  base::ScopedFD server_end_;
  std::unique_ptr<PrivateEndpoint> endpoint_;
};

TEST_F(MagicanPrivateEndpointTest, FramesBothWaysAndReportsTheClose) {
  std::vector<std::string> received;
  base::RunLoop got_two;
  base::RunLoop closed;
  endpoint_->Start(base::BindLambdaForTesting([&](std::string message) {
                     received.push_back(std::move(message));
                     if (received.size() == 2) {
                       got_two.Quit();
                     }
                   }),
                   closed.QuitClosure());

  EXPECT_TRUE(endpoint_->Send(R"({"id":1,"method":"Magican.hello"})"));
  EXPECT_TRUE(endpoint_->Send(R"({"id":2})"));
  EXPECT_EQ((std::vector<std::string>{R"({"id":1,"method":"Magican.hello"})",
                                      R"({"id":2})"}),
            ReadServer(2));

  // Split across writes, as a stream may deliver it.
  WriteServer(std::string_view(R"({"id":1,"res)"));
  WriteServer(std::string_view("ult\":{}}\0{\"id\":2}\0", 18));
  got_two.Run();
  EXPECT_EQ((std::vector<std::string>{R"({"id":1,"result":{}})",
                                      R"({"id":2})"}),
            received);

  server_end_.reset();
  closed.Run();
  EXPECT_FALSE(endpoint_->Send("{}"));
}

TEST_F(MagicanPrivateEndpointTest, DestroyingFlushesQueuedMessages) {
  endpoint_->Start(base::DoNothing(), base::DoNothing());
  EXPECT_TRUE(endpoint_->Send(R"({"id":7,"method":"Magican.revokeLane"})"));
  endpoint_.reset();
  EXPECT_EQ(
      (std::vector<std::string>{R"({"id":7,"method":"Magican.revokeLane"})"}),
      ReadServer(1));
}

}  // namespace
}  // namespace magican::automation
