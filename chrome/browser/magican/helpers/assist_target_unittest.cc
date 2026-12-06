// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/assist_target.h"

#include <string>
#include <vector>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::helpers {
namespace {

FrontApp App(std::string bundle) {
  FrontApp front;
  front.bundle_id = std::move(bundle);
  front.app = "Notes";
  front.window_title = "Today";
  front.pid = 42;
  front.security_verified = true;
  front.window_key = "id:win";
  front.element_key = "AXGroup||0";
  return front;
}

void AddDocument(base::DictValue& probe) {
  probe.Set("tabId", 7);
  probe.Set("windowId", 3);
  probe.Set("url", "https://example.test/a");
  probe.Set("documentId", "doc-1");
  probe.Set("documentOrigin", "https://example.test");
}

std::string StateOf(const HotkeyOpen& open) {
  const auto* state = open.body.FindString("state");
  return state ? *state : std::string();
}

TEST(AssistTargetTest, UnverifiedSecurityRefuses) {
  FrontApp notes = App("com.example.notes");
  notes.security_verified = false;
  notes.text = "hello";
  notes.has_selection = true;
  notes.editable = true;
  EXPECT_EQ(DecideHotkey(notes).decision, HotkeyDecision::kRefuse);
  EXPECT_FALSE(SampleChipTarget(notes, ChipPolicy()).show);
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
  AddDocument(probe);
  const auto body = BodyFromBrowserProbe(probe, "Magican", "Example");
  ASSERT_TRUE(body.has_value());
  EXPECT_EQ(*body->FindString("state"), "selection");
  EXPECT_EQ(*body->FindString("app"), "Magican");
  EXPECT_EQ(*body->FindString("windowTitle"), "Example");
  EXPECT_EQ(*body->FindString("url"), "https://example.test/a");
  EXPECT_EQ(*body->FindString("frameUrl"), "https://example.test/frame");
  EXPECT_EQ(*body->FindString("contextText"), "picked");
  EXPECT_EQ(*body->FindString("documentId"), "doc-1");
  EXPECT_EQ(*body->FindString("documentOrigin"), "https://example.test");
  EXPECT_EQ(7, body->FindInt("tabId"));
  EXPECT_EQ(3, body->FindInt("windowId"));
  EXPECT_TRUE(body->FindDouble("admitUntilMs").has_value());
  EXPECT_TRUE(body->FindBool("hasSelection").value_or(false));
  EXPECT_FALSE(body->FindBool("editable").value_or(true));

  base::DictValue bare = probe.Clone();
  bare.Remove("documentId");
  EXPECT_FALSE(BodyFromBrowserProbe(bare, "Magican", "Example").has_value());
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

  base::DictValue unavailable;
  unavailable.Set("eligible", false);
  unavailable.Set("reason", "content_script_unavailable");
  AddDocument(unavailable);
  EXPECT_FALSE(
      BodyFromBrowserProbe(unavailable, "Magican", "W").has_value());

  base::DictValue fallback;
  fallback.Set("eligible", false);
  fallback.Set("reason", "no_eligible_dom_context");
  EXPECT_FALSE(BodyFromBrowserProbe(fallback, "Magican", "W").has_value());
  AddDocument(fallback);
  const auto body = BodyFromBrowserProbe(fallback, "Magican", "W");
  ASSERT_TRUE(body.has_value());
  EXPECT_EQ(*body->FindString("state"), "empty-no-context");
  EXPECT_EQ(*body->FindString("url"), "https://example.test/a");
  EXPECT_EQ(*body->FindString("documentId"), "doc-1");
  EXPECT_TRUE(body->FindDouble("admitUntilMs").has_value());

  base::DictValue unknown;
  unknown.Set("eligible", true);
  unknown.Set("state", "secure-field");
  EXPECT_FALSE(BodyFromBrowserProbe(unknown, "Magican", "W").has_value());
}

InsertionTarget BoundNotes() {
  InsertionTarget target;
  target.app = "Notes";
  target.window_title = "Today";
  target.bundle_id = "com.example.notes";
  target.pid = 42;
  target.window_key = "id:win";
  target.element_key = "AXTextArea||1";
  target.writable = true;
  return target;
}

TEST(AssistTargetTest, InsertionTargetMatchesTitlesWhenBothExist) {
  FrontApp front = App("com.example.notes");
  front.writable = true;
  front.element_key = "AXTextArea||1";
  front.role = "AXTextArea";
  const InsertionTarget target = BoundNotes();
  EXPECT_TRUE(InsertionTargetMatches(front, target));

  InsertionTarget missing_title = target;
  missing_title.window_title.clear();
  EXPECT_FALSE(InsertionTargetMatches(front, missing_title));
  FrontApp missing_front = front;
  missing_front.window_title.clear();
  EXPECT_FALSE(InsertionTargetMatches(missing_front, target));
  InsertionTarget missing_app = target;
  missing_app.app.clear();
  EXPECT_FALSE(InsertionTargetMatches(front, missing_app));

  FrontApp other_pid = front;
  other_pid.pid = 7;
  EXPECT_FALSE(InsertionTargetMatches(other_pid, target));
  FrontApp unverified = front;
  unverified.security_verified = false;
  EXPECT_FALSE(InsertionTargetMatches(unverified, target));
  FrontApp secure = front;
  secure.role = "AXSecureTextField";
  EXPECT_FALSE(InsertionTargetMatches(secure, target));

  InsertionTarget browser = target;
  browser.bundle_id = kBrowserBundleId;
  FrontApp browser_front = front;
  browser_front.bundle_id = kBrowserBundleId;
  EXPECT_FALSE(InsertionTargetMatches(browser_front, browser));
  browser.tab_id = 7;
  browser.window_id = 3;
  browser.document_id = "doc-1";
  browser.document_origin = "https://example.test";
  browser.url = "https://example.test/a";
  browser.admit_until_ms =
      base::Time::Now().InMillisecondsSinceUnixEpoch() + 5000;
  EXPECT_FALSE(InsertionTargetMatches(browser_front, browser));
  browser.admit_until_ms =
      base::Time::Now().InMillisecondsSinceUnixEpoch() - 1;
  EXPECT_FALSE(InsertionTargetMatches(browser_front, browser));
}

TEST(AssistTargetTest, BrowserIsNotAnInsertionTarget) {
  base::DictValue body;
  body.Set("app", "Magican");
  body.Set("windowTitle", "Example");
  body.Set("bundleId", kBrowserBundleId);
  body.Set("windowKey", "id:win");
  body.Set("elementKey", "AXTextField||1");
  body.Set("pid", 42);
  body.Set("writable", true);
  AddDocument(body);
  body.Set("documentAdmitted", true);
  body.Set("elementToken", 4);
  EXPECT_FALSE(InsertionTargetFromBody(body).has_value());

  base::DictValue notes = body.Clone();
  notes.Set("bundleId", "com.example.notes");
  notes.Set("app", "Notes");
  notes.Remove("elementToken");
  EXPECT_FALSE(InsertionTargetFromBody(notes).has_value());
  notes.Set("elementToken", 4);
  const std::optional<InsertionTarget> target =
      InsertionTargetFromBody(notes);
  ASSERT_TRUE(target.has_value());
  EXPECT_EQ(target->element_token, 4);
}

TEST(AssistTargetTest, BrowserOpenRequiresACurrentAdmission) {
  base::DictValue body;
  body.Set("pid", 42);
  body.Set("windowKey", "id:win");
  body.Set("windowTitle", "Today");
  body.Set("bundleId", kBrowserBundleId);
  AddDocument(body);
  const int64_t ahead =
      base::Time::Now().InMillisecondsSinceUnixEpoch() + 5000;
  body.Set("admitUntilMs", static_cast<double>(ahead));
  FrontApp front = App(kBrowserBundleId);
  EXPECT_FALSE(BrowserAdmissionHolds(body, front));
  body.Set("documentAdmitted", true);
  EXPECT_FALSE(BrowserAdmissionHolds(body, front));
  body.Set("admitUntilMs", static_cast<double>(ahead - 10000));
  EXPECT_FALSE(BrowserAdmissionHolds(body, front));
}

TEST(AssistTargetTest, MenuTabIdIsNotABrowserAdmission) {
  base::DictValue menu;
  menu.Set("state", "selection");
  menu.Set("source", "context-menu");
  menu.Set("app", "Magican");
  menu.Set("tabId", 7);
  menu.Set("windowId", 3);
  EXPECT_FALSE(ClaimsBrowserAdmission(menu));

  base::DictValue follow_up;
  follow_up.Set("bundleId", kBrowserBundleId);
  EXPECT_TRUE(ClaimsBrowserAdmission(follow_up));
  follow_up.Remove("bundleId");
  follow_up.Set("windowKey", "id:win");
  EXPECT_TRUE(ClaimsBrowserAdmission(follow_up));
  follow_up.Remove("windowKey");
  follow_up.Set("admitUntilMs", 15.0);
  EXPECT_TRUE(ClaimsBrowserAdmission(follow_up));
}

TEST(AssistTargetTest, DecidePasteStagesOnlyAVerifiedMatch) {
  EXPECT_EQ(DecidePaste(false, "hi", true, false), PasteDecision::kAbort);
  EXPECT_EQ(DecidePaste(true, "  ", true, false), PasteDecision::kAbort);
  EXPECT_EQ(DecidePaste(true, "hi", false, false), PasteDecision::kAbort);
  EXPECT_EQ(DecidePaste(true, "hi", true, true), PasteDecision::kAbort);
  EXPECT_EQ(DecidePaste(true, " hi ", true, false), PasteDecision::kStage);
}

const base::DictValue* CatalogState(const base::ListValue& catalog,
                                    std::string_view id) {
  for (const auto& item : catalog) {
    const auto* dict = item.GetIfDict();
    const auto* name = dict ? dict->FindString("id") : nullptr;
    if (name && *name == id) {
      return dict;
    }
  }
  return nullptr;
}

bool ActionFlag(const base::DictValue& state,
                std::string_view action,
                const char* key) {
  const auto* actions = state.FindList("actions");
  if (!actions) {
    return false;
  }
  for (const auto& item : *actions) {
    const auto* dict = item.GetIfDict();
    const auto* id = dict ? dict->FindString("id") : nullptr;
    if (id && *id == action) {
      return dict->FindBool(key).value_or(false);
    }
  }
  return false;
}

TEST(AssistTargetTest, LocalCatalogLocksStateIdsAndWritableFlags) {
  const base::ListValue catalog = LocalAssistCatalog();
  std::vector<std::string> ids;
  for (const auto& item : catalog) {
    ids.push_back(*item.GetDict().FindString("id"));
  }
  EXPECT_EQ(ids, (std::vector<std::string>{
                     "selection", "selection-field", "empty-context",
                     "empty-no-context", "page-context", "files", "draft",
                     "secure", "excluded", "unsupported"}));

  const base::DictValue* selection = CatalogState(catalog, "selection");
  ASSERT_TRUE(selection);
  const auto* actions = selection->FindList("actions");
  ASSERT_TRUE(actions);
  for (const auto& item : *actions) {
    EXPECT_FALSE(
        item.GetDict().FindBool("requiresWritableTarget").value_or(true));
  }

  const base::DictValue* field = CatalogState(catalog, "selection-field");
  ASSERT_TRUE(field);
  for (const char* action :
       {"rewrite", "shorten", "clarify", "continue_draft"}) {
    EXPECT_TRUE(ActionFlag(*field, action, "requiresWritableTarget"))
        << action;
  }
  EXPECT_FALSE(ActionFlag(*field, "shorten", "requiresScreenshot"));
  EXPECT_FALSE(ActionFlag(*field, "open_hud", "requiresScreenshot"));

  const base::DictValue* secure = CatalogState(catalog, "secure");
  ASSERT_TRUE(secure);
  EXPECT_TRUE(secure->FindList("actions")->empty());
  EXPECT_FALSE(ActionFlag(*CatalogState(catalog, "excluded"), "open_hud",
                           "requiresScreenshot"));
}

TEST(AssistTargetTest, EngineCatalogMissingAStateIsNotServed) {
  base::ListValue fetched = LocalAssistCatalog();
  fetched.erase(fetched.begin());
  const base::TimeTicks now = base::TimeTicks::Now();
  const CatalogChoice missed = ChooseAssistCatalog(now, nullptr, &fetched);
  EXPECT_TRUE(missed.cache.failure);
  EXPECT_EQ(missed.states.size(), 10u);

  base::ListValue full = LocalAssistCatalog();
  const CatalogChoice held =
      ChooseAssistCatalog(now + base::Seconds(29), &missed.cache, &full);
  EXPECT_TRUE(held.cache.failure);
  EXPECT_EQ(held.cache.fetched_at, missed.cache.fetched_at);
  EXPECT_EQ(held.states.size(), 10u);

  const CatalogChoice expired =
      ChooseAssistCatalog(now + base::Seconds(30), &missed.cache, nullptr);
  EXPECT_TRUE(expired.cache.failure);
  EXPECT_EQ(expired.cache.fetched_at, now + base::Seconds(30));
}

TEST(AssistTargetTest, SupersetCatalogIsServedForTenMinutes) {
  base::ListValue fetched = LocalAssistCatalog();
  fetched.Append(base::DictValue().Set("id", "extra"));
  const base::TimeTicks now = base::TimeTicks::Now();
  const CatalogChoice served = ChooseAssistCatalog(now, nullptr, &fetched);
  EXPECT_FALSE(served.cache.failure);
  EXPECT_EQ(served.states.size(), 11u);

  const CatalogChoice fresh = ChooseAssistCatalog(
      now + base::Minutes(9) + base::Seconds(59), &served.cache, nullptr);
  EXPECT_FALSE(fresh.cache.failure);
  EXPECT_EQ(fresh.states.size(), 11u);
  EXPECT_EQ(fresh.cache.fetched_at, served.cache.fetched_at);

  const CatalogChoice stale =
      ChooseAssistCatalog(now + base::Minutes(10), &served.cache, nullptr);
  EXPECT_TRUE(stale.cache.failure);
  EXPECT_EQ(stale.states.size(), 10u);
}

TEST(AssistTargetTest, ChipReadsFocusedTextOnlyWhenTheGatesAllow) {
  ChipPolicy policy;
  EXPECT_TRUE(ChipReadsFocusedText(policy, "Notes"));
  policy.enabled = false;
  EXPECT_FALSE(ChipReadsFocusedText(policy, "Notes"));
  policy.enabled = true;
  policy.explicit_hotkey_only = true;
  EXPECT_FALSE(ChipReadsFocusedText(policy, "Notes"));
  policy.explicit_hotkey_only = false;
  policy.excluded_apps = {"Notes"};
  EXPECT_FALSE(ChipReadsFocusedText(policy, "notes"));
  EXPECT_TRUE(ChipReadsFocusedText(policy, "Mail"));
}

TEST(AssistTargetTest, ChipSkipsBrowserHelperSecureAndPolicy) {
  ChipPolicy policy;
  FrontApp browser = App(kBrowserBundleId);
  browser.editable = true;
  browser.text = "hello";
  browser.has_selection = true;
  EXPECT_FALSE(SampleChipTarget(browser, policy).show);

  FrontApp helper = App(kHelperBundleId);
  helper.editable = true;
  helper.text = "hello";
  helper.has_selection = true;
  EXPECT_FALSE(SampleChipTarget(helper, policy).show);

  FrontApp secure = App("com.apple.Notes");
  secure.role = "AXSecureTextField";
  secure.editable = true;
  secure.text = "secret";
  secure.has_selection = true;
  EXPECT_FALSE(SampleChipTarget(secure, policy).show);

  FrontApp notes = App("com.apple.Notes");
  notes.app = "Notes";
  notes.editable = true;
  notes.text = "hello";
  notes.has_selection = true;
  policy.excluded_apps = {"notes"};
  EXPECT_FALSE(SampleChipTarget(notes, policy).show);
  policy.excluded_apps.clear();
  policy.explicit_hotkey_only = true;
  EXPECT_FALSE(SampleChipTarget(notes, policy).show);
  policy.explicit_hotkey_only = false;
  policy.enabled = false;
  EXPECT_FALSE(SampleChipTarget(notes, policy).show);
}

TEST(AssistTargetTest, ChipRaisesTextTargetsOnly) {
  ChipPolicy policy;
  FrontApp notes = App("com.apple.Notes");
  notes.editable = true;
  notes.has_selection = true;
  notes.text = "hello";
  const ChipSample selected = SampleChipTarget(notes, policy);
  EXPECT_TRUE(selected.show);
  EXPECT_EQ(*selected.body.FindString("state"), "selection-field");
  EXPECT_EQ(*selected.body.FindString("source"), "accessibility");
  EXPECT_EQ(*selected.body.FindString("contextText"), "hello");

  notes.editable = false;
  EXPECT_EQ(*SampleChipTarget(notes, policy).body.FindString("state"),
            "selection");

  notes.editable = true;
  notes.has_selection = false;
  notes.text = "draft body";
  EXPECT_EQ(*SampleChipTarget(notes, policy).body.FindString("state"),
            "draft");

  notes.text.clear();
  const ChipSample empty = SampleChipTarget(notes, policy);
  EXPECT_EQ(*empty.body.FindString("state"), "empty-context");
  EXPECT_FALSE(empty.body.FindString("contextText"));

  policy.show_on_selected_text = false;
  notes.has_selection = true;
  notes.text = "hello";
  EXPECT_EQ(*SampleChipTarget(notes, policy).body.FindString("state"),
            "draft");
  policy.show_in_writable_fields = false;
  EXPECT_FALSE(SampleChipTarget(notes, policy).show);

  FrontApp finder = App(kFinderBundleId);
  finder.app = "Finder";
  finder.finder_paths = {"/tmp/notes.txt"};
  EXPECT_FALSE(SampleChipTarget(finder, ChipPolicy()).show);

  FrontApp bare = App("com.example.mail");
  EXPECT_FALSE(SampleChipTarget(bare, ChipPolicy()).show);
}

TEST(AssistTargetTest, ChipWaitsForAStableTarget) {
  ChipTrack track;
  const base::TimeTicks start = base::TimeTicks::Now();
  EXPECT_EQ(TrackChip(track, true, "a", start), ChipMotion::kHold);
  EXPECT_EQ(TrackChip(track, true, "a", start + base::Milliseconds(449)),
            ChipMotion::kHold);
  EXPECT_EQ(TrackChip(track, true, "a", start + base::Milliseconds(450)),
            ChipMotion::kShow);
  EXPECT_EQ(TrackChip(track, true, "a", start + base::Milliseconds(900)),
            ChipMotion::kHold);
  EXPECT_EQ(TrackChip(track, true, "b", start + base::Milliseconds(900)),
            ChipMotion::kHold);
  EXPECT_EQ(TrackChip(track, true, "b", start + base::Milliseconds(1350)),
            ChipMotion::kShow);
  EXPECT_EQ(TrackChip(track, false, "", start + base::Milliseconds(1350)),
            ChipMotion::kHold);
  EXPECT_EQ(TrackChip(track, false, "", start + base::Milliseconds(1800)),
            ChipMotion::kHide);
  EXPECT_EQ(TrackChip(track, false, "", start + base::Milliseconds(2300)),
            ChipMotion::kHold);
}

}  // namespace
}  // namespace magican::helpers
