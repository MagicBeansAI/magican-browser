// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/drop_speech.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/test/task_environment.h"
#include "base/test/test_future.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::helpers {
namespace {

class DropSpeechWorkerTest : public testing::Test {
 protected:
  std::optional<Message> Request(std::string method, base::DictValue args) {
    methods_.push_back(method);
    const auto* lease = args.FindString("lease");
    EXPECT_TRUE(lease);
    if (method == "voice.acquire" && lease) {
      lease_ = *lease;
    }
    base::DictValue reply;
    if (method == "voice.mic.status") {
      reply.Set("microphone", "granted");
    }
    return Message{Message::Kind::kResult, 1, {}, std::move(reply)};
  }

  Message Transcript(std::string lease) {
    return {Message::Kind::kEvent, 0, "voice.transcript",
            base::DictValue()
                .Set("lease", std::move(lease))
                .Set("transcript", "a drop")};
  }

  base::test::TaskEnvironment task_environment_;
  DropSpeechWorker worker_{base::DoNothing()};
  const DropSpeechWorker::Request request_ =
      base::BindRepeating(&DropSpeechWorkerTest::Request,
                          base::Unretained(this));
  std::string lease_;
  std::vector<std::string> methods_;
};

TEST_F(DropSpeechWorkerTest, DeliversOnlyTheReleasedHoldsOwnTranscript) {
  base::test::TestFuture<std::string> reply;
  auto capture = BeginDropSpeech(reply.GetCallback());
  ASSERT_TRUE(capture);
  EXPECT_FALSE(BeginDropSpeech(base::DoNothing()));
  ASSERT_TRUE(worker_.Poll(request_));
  worker_.OnEvent(Transcript(lease_));
  capture->Release();
  ASSERT_TRUE(worker_.Poll(request_));
  worker_.OnEvent(Transcript("old-lease"));
  ASSERT_TRUE(worker_.Poll(request_));
  EXPECT_FALSE(reply.IsReady());
  worker_.OnEvent(Transcript(lease_));
  ASSERT_TRUE(worker_.Poll(request_));
  EXPECT_EQ(reply.Get(), "a drop");
  EXPECT_EQ(methods_,
            (std::vector<std::string>{
                "voice.acquire", "voice.mic.status", "voice.speech.record",
                "voice.speech.transcribe", "voice.release"}));
}

TEST_F(DropSpeechWorkerTest, EarlyReleaseAndCancellationCarryNoTranscript) {
  base::test::TestFuture<std::string> early;
  auto capture = BeginDropSpeech(early.GetCallback());
  ASSERT_TRUE(capture);
  capture->Release();
  ASSERT_TRUE(worker_.Poll(request_));
  EXPECT_TRUE(early.Get().empty());
  EXPECT_TRUE(methods_.empty());

  base::test::TestFuture<std::string> cancelled;
  capture = BeginDropSpeech(cancelled.GetCallback());
  ASSERT_TRUE(capture);
  ASSERT_TRUE(worker_.Poll(request_));
  capture->Release();
  ASSERT_TRUE(worker_.Poll(request_));
  worker_.OnEvent(Transcript(lease_));
  capture->Cancel();
  ASSERT_TRUE(worker_.Poll(request_));
  EXPECT_TRUE(cancelled.Get().empty());
  EXPECT_EQ(methods_.back(), "voice.release");
}

}  // namespace
}  // namespace magican::helpers
