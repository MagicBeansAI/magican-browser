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
                     Dict(R"({"object":{"objectId":"0.7.4"},"hints":{}})")));
  EXPECT_FALSE(guard_.OnEvent("main", "Runtime.executionContextDestroyed",
                              Dict(R"({"executionContextId":7})")));
  EXPECT_TRUE(guard_.OnEvent("main", "Runtime.executionContextDestroyed",
                             Dict(R"({"executionContextId":1})")));
  // A destroyed context may no longer be named.
  EXPECT_FALSE(Allows(R"({"contextId":1})"));
}

// Contract v1 §7.2: Magican's overlay world is hidden like an extension
// world, whatever its origin.
TEST_F(MagicanWorldGuardTest, OverlayWorldIsHidden) {
  EXPECT_FALSE(guard_.OnEvent(
      "main", "Runtime.executionContextCreated",
      Dict(R"({"context":{"id":8,"uniqueId":"u-overlay",)"
           R"("origin":"https://example.com",)"
           R"("name":"MagicanAutomationOverlay",)"
           R"("auxData":{"isDefault":false,"type":"isolated"}}})")));
  EXPECT_FALSE(Allows(R"({"contextId":8})"));
  EXPECT_FALSE(Allows(R"({"uniqueContextId":"u-overlay"})"));
  EXPECT_FALSE(Allows(R"({"objectId":"0.8.1"})"));
  EXPECT_FALSE(guard_.OnEvent(
      "main", "Runtime.consoleAPICalled",
      Dict(R"({"type":"log","args":[],"executionContextId":8})")));
  // By its origin alone too.
  EXPECT_FALSE(guard_.OnEvent(
      "main", "Runtime.executionContextCreated",
      Dict(R"({"context":{"id":9,"uniqueId":"u-overlay-2",)"
           R"("origin":"chrome-untrusted://magican-automation-overlay",)"
           R"("name":"",)"
           R"("auxData":{"isDefault":false,"type":"isolated"}}})")));
  EXPECT_FALSE(Allows(R"({"contextId":9})"));
}

// C1, 1 Dec 22:15: P1-signals' page-signals world holds the WhatsApp ring
// binding; it is hidden like the overlay world, by name or by origin.
TEST_F(MagicanWorldGuardTest, PageSignalsWorldIsHidden) {
  EXPECT_FALSE(guard_.OnEvent(
      "main", "Runtime.executionContextCreated",
      Dict(R"({"context":{"id":10,"uniqueId":"u-signals",)"
           R"("origin":"https://web.whatsapp.com",)"
           R"("name":"MagicanPageSignals",)"
           R"("auxData":{"isDefault":false,"type":"isolated"}}})")));
  EXPECT_FALSE(Allows(R"({"contextId":10})"));
  EXPECT_FALSE(Allows(R"({"uniqueContextId":"u-signals"})"));
  EXPECT_FALSE(Allows(R"({"objectId":"0.10.1"})"));
  EXPECT_FALSE(guard_.OnEvent(
      "main", "Runtime.consoleAPICalled",
      Dict(R"({"type":"log","args":[],"executionContextId":10})")));
  EXPECT_FALSE(guard_.OnEvent(
      "main", "Runtime.executionContextCreated",
      Dict(R"({"context":{"id":11,"uniqueId":"u-signals-2",)"
           R"("origin":"chrome-untrusted://magican-page-signals",)"
           R"("name":"",)"
           R"("auxData":{"isDefault":false,"type":"isolated"}}})")));
  EXPECT_FALSE(Allows(R"({"contextId":11})"));
}

// C1, 1 Dec 00:05: every chrome-untrusted:// or chrome:// context is hidden,
// including Chrome or Magican worlds this file does not name.
TEST_F(MagicanWorldGuardTest, ChromeSchemeWorldsAreHidden) {
  EXPECT_FALSE(guard_.OnEvent(
      "main", "Runtime.executionContextCreated",
      Dict(R"({"context":{"id":12,"uniqueId":"u-untrusted",)"
           R"("origin":"chrome-untrusted://some-future-world","name":"",)"
           R"("auxData":{"isDefault":false,"type":"isolated"}}})")));
  EXPECT_FALSE(Allows(R"({"contextId":12})"));
  EXPECT_FALSE(guard_.OnEvent(
      "main", "Runtime.executionContextCreated",
      Dict(R"({"context":{"id":13,"uniqueId":"u-chrome",)"
           R"("origin":"chrome://internal-world","name":"",)"
           R"("auxData":{"isDefault":false,"type":"isolated"}}})")));
  EXPECT_FALSE(Allows(R"({"contextId":13})"));
  // A web origin that merely mentions chrome stays allowed.
  EXPECT_TRUE(guard_.OnEvent(
      "main", "Runtime.executionContextCreated",
      Dict(R"({"context":{"id":14,"uniqueId":"u-web",)"
           R"("origin":"https://chrome.example","name":"",)"
           R"("auxData":{"isDefault":false,"type":"isolated"}}})")));
  EXPECT_TRUE(Allows(R"({"contextId":14})"));
}

// By design (C1, swap r2 disposition): a Runtime.evaluate naming no context
// runs in the page's main world and is forwarded unpinned; only named
// contexts are checked.
TEST_F(MagicanWorldGuardTest, CommandsNamingNoContextAreAllowed) {
  EXPECT_TRUE(Allows(R"({"expression":"document.title"})"));
  EXPECT_TRUE(Allows(R"({"expression":"1","returnByValue":true})"));
  base::DictValue params = Dict(R"({"expression":"document.title"})");
  guard_.PinToUniqueContext("main", "Runtime.evaluate", params);
  EXPECT_FALSE(params.contains("contextId"));
  EXPECT_FALSE(params.contains("uniqueContextId"));
}

// Self round 6 (independent read, I-3): an unknown context may be an
// extension world not reported yet.
TEST_F(MagicanWorldGuardTest, UnknownContextEventsAreDropped) {
  EXPECT_FALSE(guard_.OnEvent(
      "main", "Runtime.bindingCalled",
      Dict(R"({"name":"f","payload":"x","executionContextId":9})")));
  EXPECT_FALSE(guard_.OnEvent(
      "child", "Runtime.consoleAPICalled",
      Dict(R"({"type":"log","args":[],"executionContextId":1})")));
}

// Self round 7 (independent read, I-1): an exception replayed from a
// destroyed context carries no id but keeps an extension's text and stack.
TEST_F(MagicanWorldGuardTest, ContextlessExceptionsAreDropped) {
  EXPECT_FALSE(guard_.OnEvent(
      "main", "Runtime.exceptionThrown",
      Dict(R"({"timestamp":1,"exceptionDetails":{"exceptionId":1,)"
           R"("text":"Uncaught","lineNumber":0,"columnNumber":0,)"
           R"("url":"chrome-extension://abc/content.js"}})")));
  EXPECT_TRUE(
      guard_.OnEvent("main", "Runtime.exceptionThrown",
                     Dict(R"({"exceptionDetails":{"executionContextId":1}})")));
  EXPECT_FALSE(guard_.OnEvent(
      "main", "Runtime.consoleAPICalled",
      Dict(R"({"type":"log","args":[],"executionContextId":0})")));
}

// Self round 6 (independent read, C-1, I-1): a new renderer numbers its
// contexts from 1 again.
TEST_F(MagicanWorldGuardTest, ReusedIdsTakeTheirNewMeaning) {
  // Without a clear: an allowed id re-reported as an extension world.
  EXPECT_FALSE(guard_.OnEvent(
      "main", "Runtime.executionContextCreated",
      Dict(R"({"context":{"id":1,"uniqueId":"u-ext2",)"
           R"("origin":"chrome-extension://abc","name":"x"}})")));
  EXPECT_FALSE(Allows(R"({"contextId":1})"));
  // And an extension id re-reported as a page context.
  EXPECT_TRUE(
      guard_.OnEvent("main", "Runtime.executionContextCreated",
                     Dict(R"({"context":{"id":7,"uniqueId":"u-page2",)"
                          R"("origin":"https://b.example","name":""}})")));
  EXPECT_TRUE(Allows(R"({"contextId":7})"));
  EXPECT_TRUE(guard_.OnEvent(
      "main", "Runtime.consoleAPICalled",
      Dict(R"({"type":"log","args":[],"executionContextId":7})")));
}

TEST_F(MagicanWorldGuardTest, ClearedContextsAreForgotten) {
  EXPECT_TRUE(
      guard_.OnEvent("main", "Runtime.executionContextsCleared", Dict("{}")));
  EXPECT_FALSE(Allows(R"({"contextId":1})"));
  EXPECT_FALSE(Allows(R"({"objectId":"0.1.3"})"));
}

// Self round 6 (independent read, I-2).
TEST_F(MagicanWorldGuardTest, EveryObjectIdKeyIsChecked) {
  EXPECT_FALSE(Allows(R"({"promiseObjectId":"0.7.1"})"));
  EXPECT_FALSE(Allows(R"({"prototypeObjectId":"0.7.1"})"));
  EXPECT_FALSE(Allows(R"({"errorObjectId":"0.7.1"})"));
  EXPECT_TRUE(Allows(R"({"promiseObjectId":"0.1.1"})"));
}

TEST_F(MagicanWorldGuardTest, CodeIsPinnedToTheUniqueContext) {
  base::DictValue params = Dict(R"({"expression":"1","contextId":1})");
  guard_.PinToUniqueContext("main", "Runtime.evaluate", params);
  EXPECT_FALSE(params.Find("contextId"));
  EXPECT_EQ("u-page", *params.FindString("uniqueContextId"));

  params = Dict(R"({"functionDeclaration":"f","executionContextId":1})");
  guard_.PinToUniqueContext("main", "Runtime.callFunctionOn", params);
  EXPECT_FALSE(params.Find("executionContextId"));
  EXPECT_EQ("u-page", *params.FindString("uniqueContextId"));

  // An isolated world known only from its reply has no uniqueId yet.
  guard_.OnIsolatedWorldCreated("main", Dict(R"({"executionContextId":12})"));
  params = Dict(R"({"expression":"1","contextId":12})");
  guard_.PinToUniqueContext("main", "Runtime.evaluate", params);
  EXPECT_EQ(12, params.FindInt("contextId"));

  params = Dict(R"({"nodeId":1,"executionContextId":1})");
  guard_.PinToUniqueContext("main", "DOM.resolveNode", params);
  EXPECT_EQ(1, params.FindInt("executionContextId"));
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
