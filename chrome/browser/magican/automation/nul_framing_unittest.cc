// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/nul_framing.h"

#include <string>
#include <vector>

#include "base/containers/span.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::automation {
namespace {

using std::string_literals::operator""s;

base::span<const uint8_t> Bytes(std::string_view text) {
  return base::as_byte_span(text);
}

TEST(MagicanNulFrameReaderTest, SplitsMessagesOnNul) {
  NulFrameReader reader;
  std::vector<std::string> messages;
  const std::string input = "{\"id\":1}\0{\"id\":2}\0"s;
  EXPECT_EQ(NulFrameReader::Result::kOk, reader.Append(Bytes(input), messages));
  ASSERT_EQ(2u, messages.size());
  EXPECT_EQ("{\"id\":1}", messages[0]);
  EXPECT_EQ("{\"id\":2}", messages[1]);
  EXPECT_EQ(0u, reader.buffered_bytes());
}

TEST(MagicanNulFrameReaderTest, KeepsPartialMessageAcrossReads) {
  NulFrameReader reader;
  std::vector<std::string> messages;
  EXPECT_EQ(NulFrameReader::Result::kOk,
            reader.Append(Bytes("{\"id\""), messages));
  EXPECT_TRUE(messages.empty());
  EXPECT_EQ(5u, reader.buffered_bytes());
  const std::string rest = ":7}\0{\"i"s;
  EXPECT_EQ(NulFrameReader::Result::kOk, reader.Append(Bytes(rest), messages));
  ASSERT_EQ(1u, messages.size());
  EXPECT_EQ("{\"id\":7}", messages[0]);
  EXPECT_EQ(3u, reader.buffered_bytes());
}

TEST(MagicanNulFrameReaderTest, EmptyMessageBetweenNulsIsReported) {
  NulFrameReader reader;
  std::vector<std::string> messages;
  const std::string input = "\0\0"s;
  EXPECT_EQ(NulFrameReader::Result::kOk, reader.Append(Bytes(input), messages));
  ASSERT_EQ(2u, messages.size());
  EXPECT_TRUE(messages[0].empty());
}

TEST(MagicanNulFrameReaderTest, OverflowWithoutNulIsReported) {
  NulFrameReader reader(/*max_message_bytes=*/8);
  std::vector<std::string> messages;
  EXPECT_EQ(NulFrameReader::Result::kOk,
            reader.Append(Bytes("12345678"), messages));
  EXPECT_EQ(NulFrameReader::Result::kOverflow,
            reader.Append(Bytes("9"), messages));
  EXPECT_TRUE(messages.empty());
}

TEST(MagicanNulFrameReaderTest, MessageAtTheLimitIsAccepted) {
  NulFrameReader reader(/*max_message_bytes=*/8);
  std::vector<std::string> messages;
  const std::string input = "12345678\0"s;
  EXPECT_EQ(NulFrameReader::Result::kOk, reader.Append(Bytes(input), messages));
  ASSERT_EQ(1u, messages.size());
  EXPECT_EQ("12345678", messages[0]);
}

TEST(MagicanNulFrameReaderTest, FrameMessageAppendsOneNul) {
  const std::string framed = FrameMessage("{}");
  ASSERT_EQ(3u, framed.size());
  EXPECT_EQ('\0', framed[2]);
}

}  // namespace
}  // namespace magican::automation
