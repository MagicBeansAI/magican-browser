// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_automation_status.h"

#include <optional>
#include <string>
#include <utility>

#include "base/json/json_reader.h"
#include "base/values.h"
#include "chrome/browser/magican/host/forward_table.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::host {
namespace {

base::DictValue Body(const AutomationStatusFacts& facts) {
  auto body = base::JSONReader::ReadDict(AutomationStatusBody(facts),
                                         base::JSON_PARSE_RFC);
  EXPECT_TRUE(body);
  return body ? std::move(*body) : base::DictValue();
}

AutomationStatusFacts MacFacts() {
  AutomationStatusFacts facts;
  facts.platform = "macos";
  facts.screen_capture = true;
  facts.osascript_present = true;
  facts.reminders_available = true;
  facts.apple_events = {true, std::nullopt};
  facts.accessibility = AccessibilityStatus("macos", true);
  facts.version = "1.2.3.4";
  return facts;
}

TEST(HostAutomationStatusTest, BodyHasDesktopFields) {
  const base::DictValue body = Body(MacFacts());
  EXPECT_EQ(11u, body.size());
  EXPECT_EQ(true, body.FindBool("available"));
  EXPECT_EQ(true, body.FindBool("native_automation_available"));
  EXPECT_EQ(true, body.FindBool("screen_capture"));
  EXPECT_EQ(true, body.FindBool("applescript"));
  EXPECT_EQ(true, body.FindBool("reminders_available"));
  EXPECT_EQ(false, body.FindBool("cua_driver"));
  EXPECT_EQ(false, body.FindBool("cua_available"));
  EXPECT_EQ("macos", *body.FindString("platform"));
  EXPECT_EQ("1.2.3.4", *body.FindString("version"));
  const base::DictValue* apple = body.FindDict("apple_events");
  ASSERT_TRUE(apple);
  EXPECT_EQ(2u, apple->size());
  EXPECT_EQ(true, apple->FindBool("permitted"));
  ASSERT_TRUE(apple->Find("reason"));
  EXPECT_TRUE(apple->Find("reason")->is_none());
  const base::DictValue* accessibility = body.FindDict("accessibility");
  ASSERT_TRUE(accessibility);
  EXPECT_EQ(true, accessibility->FindBool("permitted"));
  EXPECT_TRUE(accessibility->Find("reason")->is_none());
}

TEST(HostAutomationStatusTest, AvailabilityNeedsAppleEventsOrCua) {
  AutomationStatusFacts facts = MacFacts();
  facts.apple_events = {false, "denied"};
  base::DictValue body = Body(facts);
  EXPECT_EQ(false, body.FindBool("available"));
  EXPECT_EQ(false, body.FindBool("native_automation_available"));

  facts.cua_driver = true;
  facts.cua_available = true;
  body = Body(facts);
  EXPECT_EQ(true, body.FindBool("available"));
  EXPECT_EQ(false, body.FindBool("native_automation_available"));

  facts = MacFacts();
  facts.screen_capture = false;
  body = Body(facts);
  EXPECT_EQ(false, body.FindBool("available"));
}

TEST(HostAutomationStatusTest, RemindersAvailabilityReportsInstalledMacHandler) {
  AutomationStatusFacts facts = MacFacts();
  facts.apple_events = {false, "consent has not been granted"};
  EXPECT_EQ(true, Body(facts).FindBool("reminders_available"));
  facts.platform = "linux";
  EXPECT_EQ(false, Body(facts).FindBool("reminders_available"));
  facts = MacFacts();
  facts.reminders_available = false;
  EXPECT_EQ(false, Body(facts).FindBool("reminders_available"));
}

TEST(HostAutomationStatusTest, MissingAccessibilityIsReportedNotGating) {
  AutomationStatusFacts facts = MacFacts();
  facts.accessibility = AccessibilityStatus("macos", false);
  const base::DictValue body = Body(facts);
  EXPECT_EQ(true, body.FindBool("available"));
  const base::DictValue* accessibility = body.FindDict("accessibility");
  ASSERT_TRUE(accessibility);
  EXPECT_EQ(false, accessibility->FindBool("permitted"));
  ASSERT_TRUE(accessibility->FindString("reason"));
  EXPECT_NE(std::string::npos,
            accessibility->FindString("reason")->find("error 1002"));
}

TEST(HostAutomationStatusTest, AccessibilityIsNullOffMac) {
  const AutomationGrant grant = AccessibilityStatus("linux", true);
  EXPECT_FALSE(grant.permitted.has_value());
  ASSERT_TRUE(grant.reason);
  EXPECT_EQ("not applicable: Accessibility is a macOS permission",
            *grant.reason);
}

TEST(HostAutomationStatusTest, OnlyTheExactRouteIsChecked) {
  EXPECT_FALSE(ReplyForAutomationStatus("POST", "/host/automation/status"));
  EXPECT_FALSE(ReplyForAutomationStatus("GET", "/host/automation"));
  EXPECT_FALSE(ReplyForAutomationStatus("GET", "/host/automation/status/x"));
  EXPECT_TRUE(IsCheckedHostRoute("GET", "/host/automation/status"));
}

}  // namespace
}  // namespace magican::host
