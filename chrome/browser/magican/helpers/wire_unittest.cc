// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/wire.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <string>
#include <string_view>
#include <utility>

#include "base/files/scoped_file.h"
#include "base/files/scoped_temp_dir.h"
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

TEST(HelperWireTest, SharedOwnerLockSurvivesBrowserReference) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const auto path = dir.GetPath().Append("owner");
  base::ScopedFD browser_lock(
      open(path.value().c_str(), O_CREAT | O_RDWR, 0600));
  ASSERT_TRUE(browser_lock.is_valid());
  ASSERT_EQ(flock(browser_lock.get(), LOCK_EX | LOCK_NB), 0);

  std::array<int, 2> pair;
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, pair.data()), 0);
  base::ScopedFD sender(pair[0]);
  base::ScopedFD receiver(pair[1]);
  const auto deadline = base::TimeTicks::Now() + base::Seconds(1);
  ASSERT_TRUE(ShareOwnerLock(sender.get(), browser_lock.get(), -1, deadline));
  auto helper_lock = ReceiveOwnerLock(receiver.get(), deadline);
  ASSERT_TRUE(helper_lock.is_valid());
  browser_lock.reset();

  base::ScopedFD next_browser(open(path.value().c_str(), O_RDWR));
  ASSERT_TRUE(next_browser.is_valid());
  EXPECT_NE(flock(next_browser.get(), LOCK_EX | LOCK_NB), 0);
  helper_lock.reset();
  EXPECT_EQ(flock(next_browser.get(), LOCK_EX | LOCK_NB), 0);
}

TEST(HelperWireTest, DistinguishesIdleTimeoutFromClosedChannel) {
  std::array<int, 2> pair;
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, pair.data()), 0);
  base::ScopedFD writer(pair[0]);
  Channel channel{base::ScopedFD(pair[1])};
  bool timed_out = false;
  EXPECT_FALSE(channel.Receive(base::TimeTicks::Now(), &timed_out));
  EXPECT_TRUE(timed_out);
  writer.reset();
  EXPECT_FALSE(
      channel.Receive(base::TimeTicks::Now() + base::Seconds(1), &timed_out));
  EXPECT_FALSE(timed_out);
}

TEST(HelperWireTest, SpeechDescriptorsKeepTheNextJsonFrameIntact) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const auto input_path = dir.GetPath().Append("input");
  const auto output_path = dir.GetPath().Append("output");
  base::ScopedFD input_writer(
      open(input_path.value().c_str(), O_CREAT | O_WRONLY, 0600));
  ASSERT_TRUE(input_writer.is_valid());
  ASSERT_EQ(write(input_writer.get(), "voice", 5), 5);
  input_writer.reset();
  base::ScopedFD input(open(input_path.value().c_str(), O_RDONLY));
  base::ScopedFD output(
      open(output_path.value().c_str(), O_CREAT | O_WRONLY, 0600));
  ASSERT_TRUE(input.is_valid());
  ASSERT_TRUE(output.is_valid());
  ASSERT_EQ(unlink(input_path.value().c_str()), 0);
  ASSERT_EQ(unlink(output_path.value().c_str()), 0);

  std::array<int, 2> pair;
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, pair.data()), 0);
  Channel browser{base::ScopedFD(pair[0])};
  Channel helper{base::ScopedFD(pair[1])};
  const auto deadline = base::TimeTicks::Now() + base::Seconds(1);
  ASSERT_TRUE(browser.SendSpeechFiles(input.get(), output.get(), deadline));
  ASSERT_TRUE(browser.Send({Message::Kind::kRequest, 2, "ping", {}}, deadline));
  auto files = helper.ReceiveSpeechFiles(deadline);
  ASSERT_TRUE(files);
  std::array<char, 5> audio;
  ASSERT_EQ(read(files->request.get(), audio.data(), audio.size()), 5);
  EXPECT_EQ(std::string_view(audio.data(), audio.size()), "voice");
  EXPECT_EQ(write(files->response.get(), "ok", 2), 2);
  auto ping = helper.Receive(deadline);
  ASSERT_TRUE(ping);
  EXPECT_EQ(ping->id, 2);
  EXPECT_EQ(ping->name, "ping");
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
