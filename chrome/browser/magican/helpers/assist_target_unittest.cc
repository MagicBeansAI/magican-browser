// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/assist_target.h"

#include <string>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::helpers {
namespace {

FrontApp App(std::string bundle) {
  FrontApp front;
  front.bundle_id = std::move(bundle);
  front.app = "Notes";
  front.window_title = "Today";
  return front;
}

std::string StateOf(const HotkeyOpen& open) {
  const auto* state = open.body.FindString("state");
  return state ? *state : std::string();
}

TEST(AssistTargetTest, SecureRoleOrSubroleRefuses) {
  FrontApp role = App("com.example.notes");
  role.role = "AXSecureTextField";
  role.text = "secret";
  role.editable = true;
  EXPECT_EQ(DecideHotkey(role).decision, HotkeyDecision::kRefuse);

  FrontApp subrole = App("com.example.notes");
  subrole.subrole = "AXSecureTextField";
  subrole.text = "secret";
  EXPECT_EQ(DecideHotkey(subrole).decision, HotkeyDecision::kRefuse);
  EXPECT_TRUE(IsSecureTextRole("AXTextField", "AXSecureTextField"));
  EXPECT_FALSE(IsSecureTextRole("AXTextField", "AXSearchField"));
}

TEST(AssistTargetTest, BrowserProbesAndDoesNotCarryElementText) {
  FrontApp browser = App(kBrowserBundleId);
  browser.text = "page";
  browser.has_selection = true;
  const HotkeyOpen open = DecideHotkey(browser);
  EXPECT_EQ(open.decision, HotkeyDecision::kProbeBrowser);
  EXPECT_EQ(open.body.size(), 0u);
}

TEST(AssistTargetTest, HelperBundleRefuses) {
  EXPECT_EQ(DecideHotkey(App(kHelperBundleId)).decision,
            HotkeyDecision::kRefuse);
}

TEST(AssistTargetTest, SelectionDraftAndEmptyStates) {
  FrontApp selected = App("com.example.notes");
  selected.text = "hello";
  selected.has_selection = true;
  EXPECT_EQ(StateOf(DecideHotkey(selected)), "selection");

  selected.editable = true;
  EXPECT_EQ(StateOf(DecideHotkey(selected)), "selection-field");
  EXPECT_TRUE(DecideHotkey(selected).body.FindBool("hasSelection").value_or(
      false));

  FrontApp empty = App("com.example.notes");
  empty.editable = true;
  EXPECT_EQ(StateOf(DecideHotkey(empty)), "empty-context");

  empty.text = "draft";
  EXPECT_EQ(StateOf(DecideHotkey(empty)), "draft");
  EXPECT_EQ(*DecideHotkey(empty).body.FindString("contextText"), "draft");

  EXPECT_EQ(StateOf(DecideHotkey(App("com.example.notes"))),
            "empty-no-context");
}

TEST(AssistTargetTest, FinderPathsAreFilesAndEmptyFallsBack) {
  FrontApp finder = App(kFinderBundleId);
  finder.finder_paths = {"/Users/a", "/Users/b"};
  finder.text = "ignored";
  finder.has_selection = true;
  const HotkeyOpen files = DecideHotkey(finder);
  EXPECT_EQ(StateOf(files), "files");
  EXPECT_EQ(*files.body.FindString("contextText"), "- /Users/a\n- /Users/b");

  finder.finder_paths.clear();
  EXPECT_EQ(StateOf(DecideHotkey(finder)), "empty-no-context");
}

TEST(AssistTargetTest, ParseFinderSelectionKeepsAbsolutePaths) {
  const auto paths = ParseFinderSelection("note\n /Users/a \n/Users/b\n");
  ASSERT_EQ(paths.size(), 2u);
  EXPECT_EQ(paths[0], "/Users/a");
  EXPECT_EQ(paths[1], "/Users/b");

  std::string many;
  for (int i = 0; i < 60; ++i) {
    many.append("/p\n");
  }
  EXPECT_EQ(ParseFinderSelection(many).size(), 50u);

  const std::string long_path = "/" + std::string(2100, 'a');
  const auto capped = ParseFinderSelection(long_path);
  ASSERT_EQ(capped.size(), 1u);
  EXPECT_EQ(capped[0].size(), 2048u);
  EXPECT_EQ(capped[0].front(), '/');
}

TEST(AssistTargetTest, EligibleProbeCopiesFields) {
  base::DictValue probe;
  probe.Set("eligible", true);
  probe.Set("state", "selection");
  probe.Set("url", "https://example.test/a");
  probe.Set("frameUrl", "https://example.test/frame");
  probe.Set("contextText", "picked");
  probe.Set("tabId", 7);
  probe.Set("windowId", 3);
  probe.Set("hasSelection", true);
  probe.Set("isWritable", false);
  const auto body = BodyFromBrowserProbe(probe, "Magican", "Example");
  ASSERT_TRUE(body.has_value());
  EXPECT_EQ(*body->FindString("state"), "selection");
  EXPECT_EQ(*body->FindString("app"), "Magican");
  EXPECT_EQ(*body->FindString("windowTitle"), "Example");
  EXPECT_EQ(*body->FindString("url"), "https://example.test/a");
  EXPECT_EQ(*body->FindString("frameUrl"), "https://example.test/frame");
  EXPECT_EQ(*body->FindString("contextText"), "picked");
  EXPECT_EQ(7, body->FindInt("tabId"));
  EXPECT_EQ(3, body->FindInt("windowId"));
  EXPECT_TRUE(body->FindBool("hasSelection").value_or(false));
  EXPECT_FALSE(body->FindBool("editable").value_or(true));
}

TEST(AssistTargetTest, RefusedProbeDoesNotOpen) {
  base::DictValue secure;
  secure.Set("eligible", true);
  secure.Set("state", "selection");
  secure.Set("reason", "secure_field");
  EXPECT_FALSE(BodyFromBrowserProbe(secure, "Magican", "W").has_value());

  base::DictValue flag;
  flag.Set("eligible", false);
  flag.Set("secure", true);
  EXPECT_FALSE(BodyFromBrowserProbe(flag, "Magican", "W").has_value());

  for (const char* reason : {"no_active_tab", "capture_target_changed"}) {
    base::DictValue dropped;
    dropped.Set("eligible", false);
    dropped.Set("reason", reason);
    EXPECT_FALSE(BodyFromBrowserProbe(dropped, "Magican", "W").has_value());
  }

  base::DictValue fallback;
  fallback.Set("eligible", false);
  fallback.Set("reason", "no_eligible_dom_context");
  const auto body = BodyFromBrowserProbe(fallback, "Magican", "W");
  ASSERT_TRUE(body.has_value());
  EXPECT_EQ(*body->FindString("state"), "empty-no-context");
  EXPECT_FALSE(body->FindString("url"));

  base::DictValue unknown;
  unknown.Set("eligible", true);
  unknown.Set("state", "secure-field");
  EXPECT_FALSE(BodyFromBrowserProbe(unknown, "Magican", "W").has_value());
}

TEST(AssistTargetTest, InsertionTargetMatchesTitlesWhenBothExist) {
  EXPECT_TRUE(InsertionTargetMatches("Notes", "Today", "notes", "today"));
  EXPECT_TRUE(InsertionTargetMatches("Notes", "Today", "notes", ""));
  EXPECT_TRUE(InsertionTargetMatches("Notes", "", "notes", "Today"));
  EXPECT_FALSE(InsertionTargetMatches("", "Today", "notes", "Today"));
  EXPECT_FALSE(InsertionTargetMatches("Mail", "Today", "notes", "Today"));
  EXPECT_FALSE(InsertionTargetMatches("Notes", "Other", "notes", "Today"));
}

TEST(AssistTargetTest, DecidePasteStagesOnlyAVerifiedMatch) {
  EXPECT_EQ(DecidePaste(false, "hi", true, false), PasteDecision::kAbort);
  EXPECT_EQ(DecidePaste(true, "  ", true, false), PasteDecision::kAbort);
  EXPECT_EQ(DecidePaste(true, "hi", false, false), PasteDecision::kAbort);
  EXPECT_EQ(DecidePaste(true, "hi", true, true), PasteDecision::kAbort);
  EXPECT_EQ(DecidePaste(true, " hi ", true, false), PasteDecision::kStage);
}

}  // namespace
}  // namespace magican::helpers
