// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/world_guard.h"

#include <optional>
#include <string_view>

#include "base/json/json_reader.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::automation {
namespace {

base::DictValue Dict(std::string_view json) {
  std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  EXPECT_TRUE(dict) << json;
  return dict ? std::move(*dict) : base::DictValue();
}

class MagicanWorldGuardTest : public testing::Test {
 protected:
  void SetUp() override {
    // The page's own world and an extension's content-script world.
    ASSERT_TRUE(guard_.OnEvent(
        "main", "Runtime.executionContextCreated",
        Dict(R"({"context":{"id":1,"uniqueId":"u-page",)"
             R"("origin":"https://example.com","name":"",)"
             R"("auxData":{"isDefault":true,"type":"default"}}})")));
    ASSERT_FALSE(guard_.OnEvent(
        "main", "Runtime.executionContextCreated",
        Dict(R"({"context":{"id":7,"uniqueId":"u-ext",)"
             R"("origin":"chrome-extension://abcdefghijklmnop",)"
             R"("name":"Password Manager",)"
             R"("auxData":{"isDefault":false,"type":"isolated"}}})")));
  }

  bool Allows(std::string_view json, const std::string& session = "main") {
    return guard_.Allows(session, Dict(json));
  }

  WorldGuard guard_;
};

TEST_F(MagicanWorldGuardTest, ExtensionWorldEventsAreHidden) {
  EXPECT_FALSE(guard_.OnEvent("main", "Runtime.executionContextDestroyed",
                              Dict(R"({"executionContextId":7})")));
  EXPECT_TRUE(guard_.OnEvent("main", "Runtime.executionContextDestroyed",
                             Dict(R"({"executionContextId":1})")));
  EXPECT_FALSE(guard_.OnEvent(
      "main", "Runtime.consoleAPICalled",
      Dict(R"({"type":"log","args":[],"executionContextId":7})")));
  EXPECT_TRUE(guard_.OnEvent(
      "main", "Runtime.consoleAPICalled",
      Dict(R"({"type":"log","args":[],"executionContextId":1})")));
  EXPECT_FALSE(
      guard_.OnEvent("main", "Runtime.exceptionThrown",
                     Dict(R"({"exceptionDetails":{"executionContextId":7}})")));
  EXPECT_FALSE(
      guard_.OnEvent("main", "Runtime.inspectRequested",
                     Dict(R"({"object":{"objectId":"123.7.4"},"hints":{}})")));
}

TEST_F(MagicanWorldGuardTest, OnlyKnownPageContextsMayBeNamed) {
  EXPECT_TRUE(Allows(R"({"expression":"1"})"));
  EXPECT_TRUE(Allows(R"({"expression":"1","contextId":1})"));
  EXPECT_TRUE(Allows(R"({"uniqueContextId":"u-page"})"));
  EXPECT_TRUE(Allows(R"({"objectId":"-4417.1.9","arguments":[{"value":1}]})"));

  EXPECT_FALSE(Allows(R"({"expression":"1","contextId":7})"));
  EXPECT_FALSE(Allows(R"({"uniqueContextId":"u-ext"})"));
  EXPECT_FALSE(Allows(R"({"nodeId":3,"executionContextId":7})"));
  EXPECT_FALSE(Allows(R"({"objectId":"123.7.1"})"));
  EXPECT_FALSE(
      Allows(R"({"objectId":"123.1.1","arguments":[{"objectId":"123.7.2"}]})"));
}

// Self round 5 (independent read): contexts never reported fail closed.
TEST_F(MagicanWorldGuardTest, UnknownContextsAreRefused) {
  // Created after Runtime.disable, or not yet reported.
  EXPECT_FALSE(Allows(R"({"contextId":8})"));
  EXPECT_FALSE(Allows(R"({"uniqueContextId":"u-unknown"})"));
  EXPECT_FALSE(Allows(R"({"objectId":"123.8.1"})"));
  // An OOPIF session that never reported anything.
  EXPECT_FALSE(Allows(R"({"contextId":1})", "child"));
  EXPECT_TRUE(Allows(R"({"expression":"1"})", "child"));
}

// Self round 5 (independent read): other spellings of an id.
TEST_F(MagicanWorldGuardTest, NonCanonicalIdsAreRefused) {
  EXPECT_FALSE(Allows(R"({"contextId":1.0})"));
  EXPECT_FALSE(Allows(R"({"contextId":7.0})"));
  EXPECT_FALSE(Allows(R"({"contextId":"1"})"));
  EXPECT_FALSE(Allows(R"({"objectId":"0. 7.1"})"));
  EXPECT_FALSE(Allows(R"({"objectId":"0.+1.1"})"));
  EXPECT_FALSE(Allows(R"({"objectId":"0.01.1"})"));
  EXPECT_FALSE(Allows(R"({"objectId":"0.1.1 "})"));
  EXPECT_FALSE(Allows(R"({"objectId":"not-an-id"})"));
  EXPECT_FALSE(Allows(R"({"objectId":7})"));
}

TEST_F(MagicanWorldGuardTest, OwnIsolatedWorldsMayBeNamed) {
  EXPECT_FALSE(Allows(R"({"contextId":12})"));
  guard_.OnIsolatedWorldCreated("main", Dict(R"({"executionContextId":12})"));
  EXPECT_TRUE(Allows(R"({"contextId":12})"));
  EXPECT_FALSE(Allows(R"({"contextId":12})", "child"));
  // A reply naming an extension's context does not allow it.
  guard_.OnIsolatedWorldCreated("main", Dict(R"({"executionContextId":7})"));
  EXPECT_FALSE(Allows(R"({"contextId":7})"));
}

}  // namespace
}  // namespace magican::automation
