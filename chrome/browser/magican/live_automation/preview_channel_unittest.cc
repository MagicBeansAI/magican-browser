// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/preview_channel.h"

#include "base/json/json_reader.h"
#include "chrome/browser/magican/live_automation/preview_fixture.h"

namespace magican::live_automation {
namespace {

constexpr char kSession[] = "1234567890abcdef1234567890abcdef";
constexpr char kCapability[] = "liveBrowserPreview.v1";
constexpr char kCancelAck[] =
    R"({"cancelled":{"session":"1234567890abcdef1234567890abcdef","request":"1"}})";
constexpr char kMatched[] =
    R"({"matched":{"session":"1234567890abcdef1234567890abcdef","request":"2","revision":"2","handle":"22","step":"activate"}})";

class PreviewChannelTest : public test::PreviewFixture {
 protected:
  PreviewChannel channel{kScope, 4, kEnd, kCapability, kSession};

  void Prepare(PreviewChannel& target) {
    auto& local = target.preview();
    const auto read = local.TakeRead(kScope, kNow);
    ASSERT_TRUE(read);
    local.OnObservation(kScope, kNow, *read, {.revision = 1,
                                              .field_binding_id = 21,
                                              .query_generation = 1,
                                              .query_matches = false});
  }
};

// Same exchange as Magician's protocol/fixtures.rs. Compare dictionaries
// because the two writers may choose different key orders.
TEST_F(PreviewChannelTest, ReplacementWhileSelectionIsHeld) {
  Prepare(channel);
  auto expect_frame = [&](std::string_view expected) {
    const auto bytes = channel.Next(kScope, kScope, kNow);
    ASSERT_TRUE(bytes);
    auto actual = base::JSONReader::ReadDict(*bytes, base::JSON_PARSE_RFC);
    ASSERT_TRUE(actual);
    EXPECT_EQ(actual, base::JSONReader::ReadDict(expected, base::JSON_PARSE_RFC));
  };
  expect_frame(R"({"select":{"session":"1234567890abcdef1234567890abcdef","request":"1","revision":"1","handle":"21","step":"edit"}})");
  auto& local = channel.preview();
  local.OnChange(kScope, kNow, DecisionPreview::Change::kRelevant);
  expect_frame(R"({"cancel":{"session":"1234567890abcdef1234567890abcdef","request":"1"}})");
  EXPECT_FALSE(channel.Next(kScope, kScope, kNow));
  const auto read = local.TakeRead(kScope, kNow);
  ASSERT_TRUE(read);
  const ReportRow rows[] = {{4, 22}};
  local.OnObservation(kScope, kNow, *read, {.revision = 2,
                                            .query_generation = 2,
                                            .query_matches = true,
                                            .results_complete = true,
                                            .rows = rows});
  EXPECT_FALSE(channel.Next(kScope, kScope, kNow));
  EXPECT_EQ(channel.Receive(kScope, kScope, kNow, kCancelAck), Result::kStale);
  expect_frame(R"({"select":{"session":"1234567890abcdef1234567890abcdef","request":"2","revision":"2","handle":"22","step":"activate"}})");
  EXPECT_EQ(channel.Receive(kScope, kScope, kNow, kMatched), Result::kMatched);
  EXPECT_EQ(channel.Receive(kScope, kScope, kNow, kMatched), Result::kIgnored);
}


TEST_F(PreviewChannelTest, WrongRecipientDoesNotConsumeSelection) {
  Prepare(channel);
  auto other = kScope;
  ++other.connection;
  EXPECT_FALSE(channel.Next(kScope, other, kNow));
  ASSERT_TRUE(channel.Next(kScope, kScope, kNow));
  EXPECT_EQ(channel.Receive(kScope, other, kNow, "malformed"), Result::kIgnored);
  constexpr auto old =
      R"({"declined":{"session":"abcdef1234567890abcdef1234567890","request":"1"}})";
  EXPECT_EQ(channel.Receive(kScope, kScope, kNow, old), Result::kIgnored);
  constexpr auto valid =
      R"({"matched":{"session":"1234567890abcdef1234567890abcdef","request":"1","revision":"1","handle":"21","step":"edit"}})";
  EXPECT_EQ(channel.Receive(kScope, kScope, kNow, valid), Result::kMatched);
}

TEST_F(PreviewChannelTest, InvalidOwnerPayloadPermanentlyRetiresChannel) {
  const std::string invalid[] = {
      R"({"declined":{"session":"1234567890abcdef1234567890abcdef","request":"1","request":"2"}})",
      R"({"cancelled":{"session":"1234567890abcdef1234567890abcdef","request":"01"}})",
      R"({"declined":{"session":"1234567890abcdef1234567890abcdef","request":"18446744073709551616"}})",
      R"({"matched":{"session":"1234567890abcdef1234567890abcdef","request":"1","revision":"1","handle":"21","step":"execute"}})",
      R"({"declined":{"session":"0","request":"1"}})",
      std::string(1025, ' ')};
  for (const auto& bytes : invalid) {
    PreviewChannel target(kScope, 4, kEnd, kCapability, kSession);
    Prepare(target);
    ASSERT_TRUE(target.Next(kScope, kScope, kNow));
    EXPECT_EQ(target.Receive(kScope, kScope, kNow, bytes), Result::kDeclined);
    target.preview().OnChange(kScope, kNow, DecisionPreview::Change::kRelevant);
    EXPECT_FALSE(target.preview().TakeRead(kScope, kNow));
    EXPECT_EQ(target.Receive(kScope, kScope, kNow, kCancelAck),
              Result::kIgnored);
  }
}

TEST_F(PreviewChannelTest, AuthorityLossBeforePublicationIsPermanent) {
  Prepare(channel);
  auto revoked = kScope;
  ++revoked.policy_revision;
  EXPECT_FALSE(channel.Next(revoked, kScope, kNow));
  EXPECT_FALSE(channel.Next(kScope, kScope, kNow));
  PreviewChannel legacy(kScope, 4, kEnd, "", kSession);
  EXPECT_FALSE(legacy.preview().TakeRead(kScope, kNow));
  EXPECT_FALSE(legacy.Next(kScope, kScope, kNow));
}
}  // namespace
}  // namespace magican::live_automation
