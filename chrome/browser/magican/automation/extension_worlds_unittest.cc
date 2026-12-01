// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/extension_worlds.h"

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

class MagicanExtensionWorldsTest : public testing::Test {
 protected:
  void SetUp() override {
    // The page's own world and an extension's content-script world.
    ASSERT_TRUE(worlds_.OnEvent(
        "main", "Runtime.executionContextCreated",
        Dict(R"({"context":{"id":1,"uniqueId":"u-page",)"
             R"("origin":"https://example.com","name":"",)"
             R"("auxData":{"isDefault":true,"type":"default"}}})")));
    ASSERT_FALSE(worlds_.OnEvent(
        "main", "Runtime.executionContextCreated",
        Dict(R"({"context":{"id":7,"uniqueId":"u-ext",)"
             R"("origin":"chrome-extension://abcdefghijklmnop",)"
             R"("name":"Password Manager",)"
             R"("auxData":{"isDefault":false,"type":"isolated"}}})")));
  }

  ExtensionWorlds worlds_;
};

TEST_F(MagicanExtensionWorldsTest, ExtensionContextsAreHidden) {
  EXPECT_FALSE(worlds_.OnEvent("main", "Runtime.executionContextDestroyed",
                               Dict(R"({"executionContextId":7})")));
  EXPECT_TRUE(worlds_.OnEvent("main", "Runtime.executionContextDestroyed",
                              Dict(R"({"executionContextId":1})")));
  EXPECT_FALSE(worlds_.OnEvent(
      "main", "Runtime.consoleAPICalled",
      Dict(R"({"type":"log","args":[],"executionContextId":7})")));
  EXPECT_TRUE(worlds_.OnEvent(
      "main", "Runtime.consoleAPICalled",
      Dict(R"({"type":"log","args":[],"executionContextId":1})")));
  EXPECT_FALSE(worlds_.OnEvent(
      "main", "Runtime.exceptionThrown",
      Dict(R"({"exceptionDetails":{"executionContextId":7}})")));
  EXPECT_FALSE(
      worlds_.OnEvent("main", "Runtime.inspectRequested",
                      Dict(R"({"object":{"objectId":"123.7.4"},"hints":{}})")));
}

TEST_F(MagicanExtensionWorldsTest, CommandsCannotNameExtensionWorlds) {
  EXPECT_TRUE(
      worlds_.Targets("main", Dict(R"({"expression":"1","contextId":7})")));
  EXPECT_TRUE(worlds_.Targets("main", Dict(R"({"uniqueContextId":"u-ext"})")));
  EXPECT_TRUE(
      worlds_.Targets("main", Dict(R"({"nodeId":3,"executionContextId":7})")));
  // An object of the extension world, forged from the page's own id shape.
  EXPECT_TRUE(worlds_.Targets("main", Dict(R"({"objectId":"123.7.1",)"
                                           R"("functionDeclaration":"f"})")));
  EXPECT_TRUE(worlds_.Targets(
      "main", Dict(R"({"objectId":"123.1.1",)"
                   R"("arguments":[{"objectId":"123.7.2"}]})")));

  EXPECT_FALSE(
      worlds_.Targets("main", Dict(R"({"expression":"1","contextId":1})")));
  EXPECT_FALSE(worlds_.Targets("main", Dict(R"({"objectId":"123.1.9"})")));
  EXPECT_FALSE(worlds_.Targets("main", Dict(R"({"objectId":"not-an-id"})")));
  EXPECT_FALSE(worlds_.Targets("main", Dict(R"({"expression":"1"})")));
}

// An OOPIF renderer numbers its own contexts: its id 7 is not the main
// renderer's extension context 7.
TEST_F(MagicanExtensionWorldsTest, ContextIdsArePerSession) {
  EXPECT_FALSE(worlds_.Targets("child", Dict(R"({"contextId":7})")));
  EXPECT_TRUE(worlds_.Targets("child", Dict(R"({"uniqueContextId":"u-ext"})")));
}

TEST(MagicanExtensionWorldsEmptyTest, NothingRecordedNothingRefused) {
  ExtensionWorlds worlds;
  EXPECT_FALSE(worlds.Targets("main", Dict(R"({"contextId":7})")));
  EXPECT_TRUE(worlds.OnEvent(
      "main", "Runtime.executionContextCreated",
      Dict(R"({"context":{"id":2,"origin":"https://a.example","name":""}})")));
}

}  // namespace
}  // namespace magican::automation
