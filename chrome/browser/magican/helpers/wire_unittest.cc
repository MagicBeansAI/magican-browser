// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/wire.h"

#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <string>
#include <string_view>
#include <utility>

#include "base/files/scoped_file.h"
#include "base/time/time.h"
#include "chrome/browser/magican/helpers/socket.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::helpers {

TEST(HelperWireTest, RequestAndEventRoundTrip) {
  for (const auto kind : {Message::Kind::kRequest, Message::Kind::kEvent}) {
    const int id = kind == Message::Kind::kRequest ? 7 : 0;
    base::DictValue params;
    params.Set("key", std::string("a\0b", 3));
    Message message{kind, id, "voice.status", std::move(params)};
    auto frame = Encode(message);
    ASSERT_TRUE(frame);
    ASSERT_EQ(frame->back(), '\0');
    auto decoded =
        Decode(std::string_view(*frame).substr(0, frame->size() - 1));
    ASSERT_TRUE(decoded);
    EXPECT_EQ(decoded->kind, kind);
    EXPECT_EQ(decoded->id, id);
    EXPECT_EQ(decoded->name, message.name);
    EXPECT_EQ(decoded->payload, message.payload);
  }
}

TEST(HelperWireTest, RejectsWrongVersionAndMixedEnvelopes) {
  EXPECT_FALSE(Decode(R"({"v":2,"id":1,"method":"hello","params":{}})"));
  EXPECT_FALSE(Decode(R"({"v":1,"id":0,"method":"hello","params":{}})"));
  EXPECT_FALSE(Decode(R"({"v":1,"method":"hello","params":{}})"));
  EXPECT_FALSE(Decode(R"({"v":1,"event":"ready","params":{},"id":2})"));
  EXPECT_FALSE(Decode(R"({"v":1,"id":1,"result":{},"error":{}})"));
  EXPECT_FALSE(Decode(R"({"v":1,"id":1,"result":[]})"));
  EXPECT_FALSE(Decode(std::string(kMaxFrameBytes + 1, 'x')));
  EXPECT_FALSE(Encode({Message::Kind::kRequest, 1, "invalid name", {}}));
}

TEST(HelperWireTest, ReadsConsecutiveFramesFromOneConnection) {
  std::array<int, 2> pair;
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, pair.data()), 0);
  base::ScopedFD writer(pair[0]);
  Channel channel{base::ScopedFD(pair[1])};
  auto reply = Encode({Message::Kind::kResult, 7, {}, {}});
  auto event = Encode({Message::Kind::kEvent, 0, "ready", {}});
  ASSERT_TRUE(reply);
  ASSERT_TRUE(event);
  const std::string frames = *reply + *event;
  ASSERT_EQ(write(writer.get(), frames.data(), frames.size()),
            static_cast<ssize_t>(frames.size()));
  const auto deadline = base::TimeTicks::Now() + base::Seconds(1);
  auto first = channel.Receive(deadline);
  auto second = channel.Receive(deadline);
  ASSERT_TRUE(first);
  ASSERT_TRUE(second);
  EXPECT_EQ(first->id, 7);
  EXPECT_EQ(second->name, "ready");
}

TEST(HelperWireTest, LaunchControlReportsPidAndCancelsOnClose) {
  std::array<int, 2> pair;
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, pair.data()), 0);
  base::ScopedFD browser(pair[0]);
  base::ScopedFD worker(pair[1]);
  const pid_t pid = 123;
  ASSERT_EQ(write(browser.get(), &pid, sizeof(pid)),
            static_cast<ssize_t>(sizeof(pid)));
  const auto deadline = base::TimeTicks::Now() + base::Seconds(1);
  EXPECT_EQ(WaitForLaunchPid(worker.get(), deadline), pid);
  browser.reset();
  EXPECT_EQ(WaitForLaunchPid(worker.get(), deadline), 0);
}

TEST(HelperWireTest, ReplyKindIsPreserved) {
  auto result = Decode(R"({"v":1,"id":1,"result":{}})");
  auto error =
      Decode(R"({"v":1,"id":2,"error":{"code":"unsupported_method"}})");
  ASSERT_TRUE(result);
  ASSERT_TRUE(error);
  EXPECT_EQ(result->kind, Message::Kind::kResult);
  EXPECT_EQ(error->kind, Message::Kind::kError);
}

}  // namespace magican::helpers
