// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/test/scoped_feature_list.h"
#include "base/values.h"
#include "build/build_config.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/host/token_files.h"
#endif
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/magican/menus/assist_payloads.h"
#include "chrome/browser/magican/menus/contextual_assist_dom.h"
#include "chrome/browser/magican/menus/contextual_assist_script.h"
#include "chrome/browser/magican/menus/host_gateway_client.h"
#include "chrome/browser/magican/menus/magican_menu_observer.h"
#include "chrome/browser/magican/menus/menu_actions.h"
#include "ui/menus/simple_menu_model.h"
#include "chrome/common/magican_features.h"
#include "chrome/test/base/testing_profile.h"
#include "content/public/test/browser_task_environment.h"
#include "content/public/browser/context_menu_params.h"
#include "extensions/buildflags/buildflags.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "third_party/blink/public/mojom/context_menu/context_menu.mojom.h"
#include "url/gurl.h"

namespace magican::menus {
namespace {

content::ContextMenuParams PageParams(const char* frame_url) {
  content::ContextMenuParams params;
  params.page_url = GURL(frame_url);
  params.frame_url = GURL(frame_url);
  params.media_type = blink::mojom::ContextMenuDataMediaType::kNone;
  params.is_editable = false;
  return params;
}

MenuClick Click() {
  MenuClick click;
  click.page_url = GURL("https://example.com/a");
  click.tab_url = GURL("https://example.com/a");
  click.tab_title = u"Example";
  click.tab_id = 7;
  click.window_id = 3;
  click.anchor_x = 640.5;
  click.anchor_y = 400.0;
  return click;
}

const std::string* Str(const base::DictValue& dict, const char* key) {
  return dict.FindString(key);
}

TEST(MagicanMenusTest, AskItemShowsForSelectionOrEditable) {
  content::ContextMenuParams params = PageParams("https://example.com/");
  EXPECT_FALSE(ShowsAskItem(params));
  params.selection_text = u"hi";
  EXPECT_TRUE(ShowsAskItem(params));
  params.selection_text.clear();
  params.is_editable = true;
  EXPECT_TRUE(ShowsAskItem(params));
}

TEST(MagicanMenusTest, PageItemOnlyWhenNothingMoreSpecific) {
  EXPECT_TRUE(ShowsAskPageItem(PageParams("https://example.com/")));
  EXPECT_TRUE(ShowsAskPageItem(PageParams("file:///tmp/report.html")));
  EXPECT_FALSE(ShowsAskPageItem(PageParams("chrome://newtab/")));

  content::ContextMenuParams link = PageParams("https://example.com/");
  link.link_url = GURL("https://example.com/b");
  EXPECT_FALSE(ShowsAskPageItem(link));

  content::ContextMenuParams image = PageParams("https://example.com/");
  image.media_type = blink::mojom::ContextMenuDataMediaType::kImage;
  EXPECT_FALSE(ShowsAskPageItem(image));

  content::ContextMenuParams selection = PageParams("https://example.com/");
  selection.selection_text = u"x";
  EXPECT_FALSE(ShowsAskPageItem(selection));
  EXPECT_TRUE(ShowsNotesItem(selection));
}

TEST(MagicanMenusTest, AskPayloadFromMenuSelection) {
  MenuClick click = Click();
  click.selection_text = u"  hello world \n";
  std::optional<base::DictValue> payload = BuildAskPayload(click, nullptr);
  ASSERT_TRUE(payload);
  EXPECT_EQ(*Str(*payload, "source"), "chrome_context_menu");
  EXPECT_EQ(*Str(*payload, "state"), "selection");
  EXPECT_EQ(*Str(*payload, "app"), "Google Chrome");
  EXPECT_EQ(*Str(*payload, "windowTitle"), "Example");
  EXPECT_EQ(*Str(*payload, "url"), "https://example.com/a");
  EXPECT_TRUE(payload->Find("frameUrl")->is_none());
  EXPECT_EQ(payload->FindBool("editable"), false);
  EXPECT_EQ(payload->FindBool("hasSelection"), true);
  EXPECT_EQ(payload->FindInt("selectedTextLength"), 11);
  EXPECT_EQ(payload->FindInt("tabId"), 7);
  EXPECT_EQ(payload->FindInt("windowId"), 3);
  EXPECT_EQ(payload->FindDouble("anchorX"), 640.5);
  EXPECT_EQ(*Str(*payload, "contextText"), "hello world");
}

TEST(MagicanMenusTest, AskPayloadDraftFromField) {
  MenuClick click = Click();
  click.editable = true;
  base::DictValue context;
  context.Set("ok", true);
  context.Set("contextText", "draft text");
  context.Set("hasSelection", false);
  std::optional<base::DictValue> payload = BuildAskPayload(click, &context);
  ASSERT_TRUE(payload);
  EXPECT_EQ(*Str(*payload, "state"), "draft");
  EXPECT_EQ(*Str(*payload, "contextText"), "draft text");
  EXPECT_EQ(payload->FindBool("hasSelection"), false);
  EXPECT_EQ(payload->FindInt("selectedTextLength"), 0);
}

TEST(MagicanMenusTest, AskPayloadEmptyFieldHasNoContextText) {
  MenuClick click = Click();
  click.editable = true;
  std::optional<base::DictValue> payload = BuildAskPayload(click, nullptr);
  ASSERT_TRUE(payload);
  EXPECT_EQ(*Str(*payload, "state"), "empty-context");
  EXPECT_FALSE(payload->Find("contextText"));
}

TEST(MagicanMenusTest, AdmissionFailureHasNoContextText) {
  MenuClick click = Click();
  click.selection_text = u"secret selection";
  click.frame_url = GURL("https://example.com/a");
  std::optional<base::DictValue> payload = BuildAdmissionFailurePayload(click);
  ASSERT_TRUE(payload);
  EXPECT_EQ(*Str(*payload, "state"), "admission-failed");
  EXPECT_FALSE(payload->Find("contextText"));
  EXPECT_EQ(payload->FindBool("hasSelection"), false);
  EXPECT_EQ(payload->FindInt("selectedTextLength"), 0);
  EXPECT_EQ(payload->FindInt("tabId"), 7);
  EXPECT_EQ(*Str(*payload, "frameUrl"), "https://example.com/a");

  MenuClick no_tab = Click();
  no_tab.tab_id.reset();
  EXPECT_FALSE(BuildAdmissionFailurePayload(no_tab));
}

TEST(MagicanMenusTest, AskRefusesSecureFieldAndNoState) {
  MenuClick click = Click();
  click.editable = true;
  base::DictValue secure;
  secure.Set("ok", true);
  secure.Set("secure", true);
  secure.Set("contextText", "secret-selection");
  EXPECT_FALSE(BuildAskPayload(click, &secure));

  MenuClick nothing = Click();
  EXPECT_FALSE(BuildAskPayload(nothing, nullptr));
}

TEST(MagicanMenusTest, AskSelectionInFieldFromPageContext) {
  MenuClick click = Click();
  click.editable = true;
  base::DictValue context;
  context.Set("ok", true);
  context.Set("hasSelection", true);
  context.Set("contextText", "picked");
  context.Set("selectedTextLength", 6);
  std::optional<base::DictValue> payload = BuildAskPayload(click, &context);
  ASSERT_TRUE(payload);
  EXPECT_EQ(*Str(*payload, "state"), "selection-field");
  EXPECT_EQ(payload->FindInt("selectedTextLength"), 6);
}

TEST(MagicanMenusTest, PagePayload) {
  std::optional<base::DictValue> payload = BuildAskPagePayload(Click());
  ASSERT_TRUE(payload);
  EXPECT_EQ(*Str(*payload, "state"), "page-context");
  EXPECT_EQ(*Str(*payload, "url"), "https://example.com/a");
  EXPECT_FALSE(payload->Find("frameUrl"));
  EXPECT_FALSE(payload->Find("contextText"));

  MenuClick internal = Click();
  internal.page_url = GURL("chrome://settings/");
  EXPECT_FALSE(BuildAskPagePayload(internal));

  MenuClick no_anchor = Click();
  no_anchor.anchor_x.reset();
  std::optional<base::DictValue> without = BuildAskPagePayload(no_anchor);
  ASSERT_TRUE(without);
  EXPECT_FALSE(without->Find("anchorX"));
  EXPECT_FALSE(without->Find("anchorY"));
}

TEST(MagicanMenusTest, NotesPayloadMatchesTheExtension) {
  MenuClick click = Click();
  click.selection_text = u"\tkeep this ";
  std::optional<base::DictValue> payload =
      BuildNotesPayload(click, "8a4f3c2e-0000-4000-8000-000000000001");
  ASSERT_TRUE(payload);
  EXPECT_EQ(payload->size(), 5u);
  EXPECT_EQ(*Str(*payload, "text"), "keep this");
  EXPECT_EQ(*Str(*payload, "source_url"), "https://example.com/a");
  EXPECT_EQ(*Str(*payload, "source_title"), "Example");
  EXPECT_EQ(*Str(*payload, "source_app"), "Google Chrome");
  EXPECT_EQ(*Str(*payload, "capture_id"),
            "8a4f3c2e-0000-4000-8000-000000000001");

  MenuClick blank = Click();
  blank.selection_text = u"   ";
  EXPECT_FALSE(BuildNotesPayload(blank, "id"));
}

TEST(MagicanMenusTest, TrimsAsJavaScriptDoes) {
  MenuClick click = Click();
  // U+FEFF is trimmed by String.prototype.trim(); U+0085 is not.
  click.selection_text = u"\uFEFF\u3000a b\u2028";
  std::optional<base::DictValue> notes = BuildNotesPayload(click, "id");
  ASSERT_TRUE(notes);
  EXPECT_EQ(*Str(*notes, "text"), "a b");

  click.selection_text = u"\u0085x\u0085";
  notes = BuildNotesPayload(click, "id");
  ASSERT_TRUE(notes);
  EXPECT_EQ(*Str(*notes, "text"), "\u0085x\u0085");
}

TEST(MagicanMenusTest, ProbeRankingMatchesTheExtension) {
  base::DictValue ineligible;
  ineligible.Set("eligible", false);
  base::DictValue draft;
  draft.Set("eligible", true);
  draft.Set("state", "draft");
  base::DictValue selection;
  selection.Set("eligible", true);
  selection.Set("state", "selection");
  base::DictValue field;
  field.Set("eligible", true);
  field.Set("state", "selection-field");
  EXPECT_EQ(ProbeRank(ineligible), 0);
  EXPECT_EQ(ProbeRank(draft), 20);
  EXPECT_EQ(ProbeRank(selection), 35);
  EXPECT_EQ(ProbeRank(field), 40);

  std::vector<base::DictValue> answers;
  answers.push_back(draft.Clone());
  answers.push_back(selection.Clone());
  answers.push_back(selection.Clone());
  answers[1].Set("frameId", 1);
  answers[2].Set("frameId", 2);
  const base::DictValue* best = BestProbe(answers);
  ASSERT_TRUE(best);
  EXPECT_EQ(best->FindInt("frameId"), 1);
  EXPECT_FALSE(BestProbe({}));
}

TEST(MagicanMenusTest, IneligibleReasons) {
  EXPECT_EQ(SummarizeIneligible({}), "content_script_unavailable");
  std::vector<base::DictValue> answers;
  base::DictValue none;
  none.Set("ok", true);
  none.Set("reason", "none");
  answers.push_back(none.Clone());
  EXPECT_EQ(SummarizeIneligible(answers), "content_script_unavailable");
  answers[0].Set("focusedFrame", true);
  EXPECT_EQ(SummarizeIneligible(answers), "no_eligible_dom_context");
  EXPECT_EQ(SummarizeIneligible(answers, /*complete=*/false),
            "content_script_unavailable");
  std::vector<base::DictValue> blank;
  blank.emplace_back().Set("ok", true);
  EXPECT_EQ(SummarizeIneligible(blank), "content_script_unavailable");
  std::vector<base::DictValue> eligible;
  auto& eligible_answer = eligible.emplace_back();
  eligible_answer.Set("eligible", true);
  eligible_answer.Set("reason", "none");
  EXPECT_EQ(SummarizeIneligible(eligible), "content_script_unavailable");
  base::DictValue secure;
  secure.Set("ok", true);
  secure.Set("reason", "secure_field");
  answers.push_back(secure.Clone());
  EXPECT_EQ(SummarizeIneligible(answers), "secure_field");
  EXPECT_EQ(SummarizeIneligible(answers, /*complete=*/false), "secure_field");
}

TEST(MagicanMenusTest, ScriptableUrls) {
  EXPECT_TRUE(IsScriptableUrl(GURL("https://example.com/")));
  EXPECT_TRUE(IsScriptableUrl(GURL("http://127.0.0.1:3002/")));
  EXPECT_TRUE(IsScriptableUrl(GURL("file:///tmp/a.html")));
  EXPECT_FALSE(IsScriptableUrl(GURL("chrome://settings/")));
  EXPECT_FALSE(IsScriptableUrl(GURL("about:blank")));
}

#if BUILDFLAG(ENABLE_EXTENSIONS)
TEST(MagicanMenusTest, WebstorePagesAreOffLimits) {
  EXPECT_TRUE(IsWebstorePage(GURL("https://chromewebstore.google.com/")));
  EXPECT_TRUE(
      IsWebstorePage(GURL("https://chromewebstore.google.com/detail/abc")));
  EXPECT_FALSE(IsWebstorePage(GURL("https://example.com/")));
}
#endif

TEST(MagicanMenusTest, PageTextIsBoundedOnACharacterBoundary) {
  base::DictValue answer;
  answer.Set("ok", true);
  // Two-byte characters fit the limit exactly; three-byte ones straddle it.
  // The cut never splits a character.
  std::string text;
  while (text.size() < kMaxPageTextBytes + 16) {
    text += "\xC3\xA9";  // U+00E9
  }
  answer.Set("pageText", text);
  const std::string bounded = BoundedPageText(answer);
  EXPECT_LE(bounded.size(), kMaxPageTextBytes);
  EXPECT_GT(bounded.size(), kMaxPageTextBytes - 4);
  EXPECT_TRUE(base::IsStringUTF8(bounded));

  std::string wide;
  while (wide.size() < kMaxPageTextBytes + 16) {
    wide += "\xE2\x82\xAC";  // U+20AC
  }
  answer.Set("pageText", wide);
  EXPECT_TRUE(base::IsStringUTF8(BoundedPageText(answer)));
  EXPECT_LE(BoundedPageText(answer).size(), kMaxPageTextBytes);
}

TEST(MagicanMenusTest, PageTextIsEmptyWithoutAnAnswerOrText) {
  EXPECT_TRUE(BoundedPageText(std::nullopt).empty());
  base::DictValue no_text;
  no_text.Set("ok", true);
  EXPECT_TRUE(BoundedPageText(no_text).empty());
  base::DictValue not_a_string;
  not_a_string.Set("pageText", 7);
  EXPECT_TRUE(BoundedPageText(not_a_string).empty());
  base::DictValue plain;
  plain.Set("pageText", "one two three");
  EXPECT_EQ(BoundedPageText(plain), "one two three");
}

TEST(MagicanMenusTest, PageTextScriptReadsNoFormValuesOrPrivateRegions) {
  const std::string script = base::UTF16ToUTF8(
      BuildContextualAssistScript(AssistScript::kPageText));
  // It reads text nodes only, so no field's value property is read.
  EXPECT_NE(script.find("Node.TEXT_NODE"), std::string::npos);
  EXPECT_NE(script.find("substringData"), std::string::npos);
  // Whole subtrees are refused for fields, editable regions, hidden nodes
  // and the extension's private-container selector.
  for (const char* guard : {"'TEXTAREA'", "'INPUT'", "isContentEditable",
                            "aria-hidden", "SENSITIVE_CONTAINER_SELECTOR",
                            "descend = !skipsSubtree(node)",
                            "MAX_PAGE_TEXT_CHARS"}) {
    EXPECT_NE(script.find(guard), std::string::npos) << guard;
  }
  // The frame answer is kept only with `ok: true`, for both page scripts.
  EXPECT_NE(script.find("ok: true"), std::string::npos);
  EXPECT_NE(base::UTF16ToUTF8(
                BuildContextualAssistScript(AssistScript::kPageMetadata))
                .find("ok: true"),
            std::string::npos);
}

TEST(MagicanMenusTest, PageTextScriptBoundsEveryNodeVisitAndEveryTextRead) {
  const std::string script = base::UTF16ToUTF8(
      BuildContextualAssistScript(AssistScript::kPageText));
  // The walker has no filter, so every node it returns, kept or skipped, is
  // counted by the one loop guard before anything is read or styled.
  EXPECT_NE(script.find("NodeFilter.SHOW_ALL)"), std::string::npos);
  EXPECT_EQ(script.find("acceptNode"), std::string::npos);
  const size_t guard = script.find("++visits <= MAX_PAGE_TEXT_VISITS");
  const size_t styled = script.find("skipsSubtree(node)");
  ASSERT_NE(guard, std::string::npos);
  ASSERT_NE(styled, std::string::npos);
  EXPECT_LT(guard, styled);
  // A text node is cut before it is normalised, and the output is bounded.
  const size_t start = script.find("MAX_PAGE_TEXT_CHARS = 40000");
  ASSERT_NE(start, std::string::npos);
  const size_t cut = script.find("substringData(", start);
  const size_t normalise = script.find("replace(/", start);
  ASSERT_NE(cut, std::string::npos);
  ASSERT_NE(normalise, std::string::npos);
  EXPECT_LT(cut, normalise);
  EXPECT_NE(script.find("MAX_PAGE_TEXT_NODE_CHARS"), std::string::npos);
  EXPECT_NE(script.find("used < MAX_PAGE_TEXT_CHARS"), std::string::npos);
  EXPECT_NE(script.find(".slice(0, MAX_PAGE_TEXT_CHARS)"), std::string::npos);
}

TEST(MagicanMenusTest, PageTextScriptComposesWithTheOtherPageScripts) {
  // Every page script is its own case, so none of them shadows another.
  const std::u16string page_text =
      BuildContextualAssistScript(AssistScript::kPageText);
  for (AssistScript other :
       {AssistScript::kPageMetadata, AssistScript::kGlanceRouteEvidence,
        AssistScript::kArticleReadingTime}) {
    EXPECT_NE(BuildContextualAssistScript(other), page_text);
  }
}

TEST(MagicanMenusTest, HostTokenPathIsTheGatewayRunFile) {
  EXPECT_TRUE(HostGatewayTokenPath(base::FilePath()).empty());
  const base::FilePath root("/Volumes/SettingsRoot");
  EXPECT_EQ(HostGatewayTokenPath(root),
            root.AppendASCII("run").AppendASCII(kHostTokenFileName));
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  EXPECT_FALSE(base::PathExists(HostGatewayTokenPath(dir.GetPath())));
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
TEST(MagicanMenusTest, SettingsRootTokenIsNotTheHomeNotesFile) {
  const base::FilePath home("/Users/someone");
  const base::FilePath root =
      host::GatewayRuntimeRootFrom("", "", "/Volumes/SettingsRoot", home);
  const base::FilePath path = HostGatewayTokenPath(root);
  EXPECT_EQ(path, base::FilePath("/Volumes/SettingsRoot")
                      .AppendASCII("run")
                      .AppendASCII(kHostTokenFileName));
  EXPECT_NE(path, home.AppendASCII("MagicianNotes")
                      .AppendASCII("run")
                      .AppendASCII(kHostTokenFileName));
}
#endif

void ExpectLayout(const ContextMenuLayout& layout,
                 bool ask,
                 const std::vector<ContextMenuRow>& rows) {
  EXPECT_EQ(layout.top_level_ask, ask);
  EXPECT_EQ(layout.submenu, rows);
}

TEST(MagicanMenusTest, HybridSelectionInAField) {
  content::ContextMenuParams params = PageParams("https://example.com/");
  params.selection_text = u"hi";
  params.is_editable = true;
  ExpectLayout(LayoutContextMenu(params, true), true,
               {ContextMenuRow::kRewrite, ContextMenuRow::kShorten,
                ContextMenuRow::kClarify, ContextMenuRow::kSeparator,
                ContextMenuRow::kMore, ContextMenuRow::kSeparator,
                ContextMenuRow::kEverydayMagic});
  ExpectLayout(LayoutContextMenu(params, false), true,
               {ContextMenuRow::kRewrite, ContextMenuRow::kShorten,
                ContextMenuRow::kClarify, ContextMenuRow::kSeparator,
                ContextMenuRow::kMore});
}

TEST(MagicanMenusTest, HybridSelectionOnly) {
  content::ContextMenuParams params = PageParams("https://example.com/");
  params.selection_text = u"hi";
  ExpectLayout(LayoutContextMenu(params, true), true,
               {ContextMenuRow::kSummarize, ContextMenuRow::kReply,
                ContextMenuRow::kSaveToNotes, ContextMenuRow::kSeparator,
                ContextMenuRow::kMore, ContextMenuRow::kSeparator,
                ContextMenuRow::kEverydayMagic});
  ExpectLayout(LayoutContextMenu(params, false), true,
               {ContextMenuRow::kSummarize, ContextMenuRow::kReply,
                ContextMenuRow::kSaveToNotes, ContextMenuRow::kSeparator,
                ContextMenuRow::kMore});
}

TEST(MagicanMenusTest, HybridEmptyFieldIsAskPlusEverydayMagic) {
  content::ContextMenuParams params = PageParams("https://example.com/");
  params.is_editable = true;
  ExpectLayout(LayoutContextMenu(params, true), true,
               {ContextMenuRow::kEverydayMagic});
  ExpectLayout(LayoutContextMenu(params, false), true, {});
}

TEST(MagicanMenusTest, HybridPageHasTopLevelAsk) {
  content::ContextMenuParams params = PageParams("https://example.com/");
  ExpectLayout(LayoutContextMenu(params, true), true,
               {ContextMenuRow::kSummarizePage, ContextMenuRow::kAskPage,
                ContextMenuRow::kSeparator, ContextMenuRow::kMore,
                ContextMenuRow::kSeparator, ContextMenuRow::kEverydayMagic});
  ExpectLayout(LayoutContextMenu(params, false), true,
               {ContextMenuRow::kSummarizePage, ContextMenuRow::kAskPage,
                ContextMenuRow::kSeparator, ContextMenuRow::kMore});
}

TEST(MagicanMenusTest, SavePageDropNeedsAnEligiblePageAndHost) {
  auto params = PageParams("https://example.com/report");
  ExpectLayout(LayoutContextMenu(params, false, true), true,
               {ContextMenuRow::kSummarizePage, ContextMenuRow::kAskPage,
                ContextMenuRow::kSavePageDrop, ContextMenuRow::kSeparator,
                ContextMenuRow::kMore});
  params = PageParams("file:///tmp/report.html");
  ExpectLayout(LayoutContextMenu(params, false, true), true,
               {ContextMenuRow::kSummarizePage, ContextMenuRow::kAskPage,
                ContextMenuRow::kSeparator, ContextMenuRow::kMore});
}

TEST(MagicanMenusTest, DrawOverlaySitsBeforeEverydayMagic) {
  // `show_draw_overlay` (the fourth argument) is the macOS Draw row. It
  // lands before Everyday Magic, after its own separator, in every submenu
  // shape, and alone when nothing else shows.
  auto page = PageParams("https://example.com/");
  ExpectLayout(LayoutContextMenu(page, false, false, true), true,
               {ContextMenuRow::kSummarizePage, ContextMenuRow::kAskPage,
                ContextMenuRow::kSeparator, ContextMenuRow::kMore,
                ContextMenuRow::kSeparator, ContextMenuRow::kDrawOverlay});
  ExpectLayout(LayoutContextMenu(page, true, false, true), true,
               {ContextMenuRow::kSummarizePage, ContextMenuRow::kAskPage,
                ContextMenuRow::kSeparator, ContextMenuRow::kMore,
                ContextMenuRow::kSeparator, ContextMenuRow::kDrawOverlay,
                ContextMenuRow::kSeparator, ContextMenuRow::kEverydayMagic});
  auto field = PageParams("https://example.com/");
  field.selection_text = u"hi";
  field.is_editable = true;
  ExpectLayout(LayoutContextMenu(field, false, false, true), true,
               {ContextMenuRow::kRewrite, ContextMenuRow::kShorten,
                ContextMenuRow::kClarify, ContextMenuRow::kSeparator,
                ContextMenuRow::kMore, ContextMenuRow::kSeparator,
                ContextMenuRow::kDrawOverlay});

  content::ContextMenuParams link = PageParams("https://example.com/");
  link.link_url = GURL("https://example.com/b");
  ExpectLayout(LayoutContextMenu(link, false, false, true), false,
               {ContextMenuRow::kDrawOverlay});
  ExpectLayout(LayoutContextMenu(link, true, false, true), false,
               {ContextMenuRow::kDrawOverlay, ContextMenuRow::kSeparator,
                ContextMenuRow::kEverydayMagic});
}

TEST(MagicanMenusTest, PageDropOnlySavesTitleAndCleanLink) {
  auto payload = BuildPageDropPayload(
      GURL("https://user:password@example.com/report?token=test#fragment"),
      u" Report  title ", "capture-1");
  ASSERT_TRUE(payload);
  EXPECT_EQ(*payload->FindString("text"), "Report title");
  EXPECT_EQ(*payload->FindString("source_url"), "https://example.com/report");
  EXPECT_EQ(*payload->FindString("capture_id"), "capture-1");
  EXPECT_FALSE(BuildPageDropPayload(GURL("file:///tmp/report"), u"Report",
                                    "capture-1"));
}

TEST(MagicanMenusTest, HybridLinkOrImageIsEverydayMagicOrHidden) {
  content::ContextMenuParams link = PageParams("https://example.com/");
  link.link_url = GURL("https://example.com/b");
  ExpectLayout(LayoutContextMenu(link, false), false, {});
  ExpectLayout(LayoutContextMenu(link, true), false,
               {ContextMenuRow::kEverydayMagic});

  content::ContextMenuParams image = PageParams("https://example.com/");
  image.media_type = blink::mojom::ContextMenuDataMediaType::kImage;
  ExpectLayout(LayoutContextMenu(image, true), false,
               {ContextMenuRow::kEverydayMagic});
}

TEST(MagicanMenusTest, SelectionProbeRejectsASecureOrFailedAnswer) {
  EXPECT_TRUE(SelectionProbeAdmits(true, true, true, true, false));
  EXPECT_FALSE(SelectionProbeAdmits(true, true, true, true, true));
  EXPECT_FALSE(SelectionProbeAdmits(true, true, true, true, std::nullopt));
  EXPECT_FALSE(SelectionProbeAdmits(false, true, true, true, false));
  EXPECT_FALSE(SelectionProbeAdmits(true, false, true, true, false));
  EXPECT_FALSE(SelectionProbeAdmits(true, true, false, true, false));
  EXPECT_FALSE(SelectionProbeAdmits(true, true, true, false, false));
}

TEST(MagicanMenusTest, WritingActionDraftPromptCoversEveryMenuCommand) {
  EXPECT_STREQ(WritingActionDraftPrompt("summarize"),
               "Summarize this selection");
  EXPECT_STREQ(WritingActionDraftPrompt("summarize_page"),
               "Summarize this page");
  EXPECT_STREQ(WritingActionDraftPrompt("rewrite"), "Rewrite this selection");
  EXPECT_STREQ(WritingActionDraftPrompt("shorten"), "Shorten this selection");
  EXPECT_STREQ(WritingActionDraftPrompt("clarify"), "Clarify this selection");
  EXPECT_STREQ(WritingActionDraftPrompt("draft_reply"),
               "Draft a reply to this selection");
  EXPECT_STREQ(WritingActionDraftPrompt(""), "");
  EXPECT_STREQ(WritingActionDraftPrompt("unknown"), "");
}

class RecordsCommands : public ui::SimpleMenuModel::Delegate {
 public:
  void ExecuteCommand(int /*command_id*/, int /*event_flags*/) override {}
};

TEST(MagicanMenusTest, PageMenuRefreshUpdatesTheChildActions) {
  RecordsCommands delegate;
  ui::SimpleMenuModel model(&delegate);
  model.AddItem(IDC_CONTENT_CONTEXT_MAGICAN_ASK_PAGE, u"Ask page");
  model.AddItem(IDC_CONTENT_CONTEXT_MAGICAN_SUMMARIZE_PAGE, u"Summarize page");
  model.AddSeparator(ui::NORMAL_SEPARATOR);
  model.AddItem(IDC_CONTENT_CONTEXT_MAGICAN_MORE, u"More");
  model.AddSeparator(ui::NORMAL_SEPARATOR);
  model.AddCheckItem(IDC_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC,
                     u"Everyday Magic");

  const std::vector<int> disabled =
      MarkEngineActionsEnabled(model, /*top_level_ask=*/false, false);
  EXPECT_EQ(disabled,
            std::vector<int>({IDC_CONTENT_CONTEXT_MAGICAN_ASK_PAGE,
                              IDC_CONTENT_CONTEXT_MAGICAN_SUMMARIZE_PAGE,
                              IDC_CONTENT_CONTEXT_MAGICAN_MORE}));
  EXPECT_FALSE(model.IsEnabledAt(
      model.GetIndexOfCommandId(IDC_CONTENT_CONTEXT_MAGICAN_ASK_PAGE).value()));
  EXPECT_FALSE(model.IsEnabledAt(
      model.GetIndexOfCommandId(IDC_CONTENT_CONTEXT_MAGICAN_SUMMARIZE_PAGE)
          .value()));
  EXPECT_TRUE(model.IsEnabledAt(
      model.GetIndexOfCommandId(IDC_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC)
          .value()));
  EXPECT_FALSE(
      model.GetIndexOfCommandId(IDC_CONTENT_CONTEXT_MAGICAN_ASK).has_value());

  const std::vector<int> enabled =
      MarkEngineActionsEnabled(model, /*top_level_ask=*/false, true);
  EXPECT_EQ(enabled, disabled);
  EXPECT_TRUE(model.IsEnabledAt(
      model.GetIndexOfCommandId(IDC_CONTENT_CONTEXT_MAGICAN_ASK_PAGE).value()));
  EXPECT_TRUE(model.IsEnabledAt(
      model.GetIndexOfCommandId(IDC_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC)
          .value()));
}

TEST(MagicanMenusTest, EditableSubmenuRefreshIncludesTopLevelAsk) {
  RecordsCommands delegate;
  ui::SimpleMenuModel model(&delegate);
  model.AddItem(IDC_CONTENT_CONTEXT_MAGICAN_REWRITE, u"Rewrite");
  model.AddItem(IDC_CONTENT_CONTEXT_MAGICAN_SHORTEN, u"Shorten");
  model.AddItem(IDC_CONTENT_CONTEXT_MAGICAN_CLARIFY, u"Clarify");
  model.AddSeparator(ui::NORMAL_SEPARATOR);
  model.AddItem(IDC_CONTENT_CONTEXT_MAGICAN_MORE, u"More");
  model.AddSeparator(ui::NORMAL_SEPARATOR);
  model.AddCheckItem(IDC_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC,
                     u"Everyday Magic");

  const std::vector<int> disabled =
      MarkEngineActionsEnabled(model, /*top_level_ask=*/true, false);
  EXPECT_EQ(disabled,
            std::vector<int>({IDC_CONTENT_CONTEXT_MAGICAN_ASK,
                              IDC_CONTENT_CONTEXT_MAGICAN_REWRITE,
                              IDC_CONTENT_CONTEXT_MAGICAN_SHORTEN,
                              IDC_CONTENT_CONTEXT_MAGICAN_CLARIFY,
                              IDC_CONTENT_CONTEXT_MAGICAN_MORE}));
  EXPECT_FALSE(model.IsEnabledAt(
      model.GetIndexOfCommandId(IDC_CONTENT_CONTEXT_MAGICAN_MORE)
          .value()));
  EXPECT_TRUE(model.IsEnabledAt(
      model.GetIndexOfCommandId(IDC_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC)
          .value()));
  EXPECT_FALSE(
      model.GetIndexOfCommandId(IDC_CONTENT_CONTEXT_MAGICAN_ASK).has_value());
}

class MagicanMenuVisibilityTest : public testing::Test {
 protected:
  content::BrowserTaskEnvironment task_environment_;
  TestingProfile profile_;
  base::test::ScopedFeatureList features_;
};

TEST_F(MagicanMenuVisibilityTest, RegularProfileShowsWhenAutomationIsOn) {
  features_.InitAndEnableFeature(chrome::features::kMagicanNativeAutomation);
  EXPECT_TRUE(MagicanMenuObserver::ShouldShow(&profile_));
}

TEST_F(MagicanMenuVisibilityTest, KillSwitchHidesTheMenu) {
  features_.InitAndDisableFeature(chrome::features::kMagicanNativeAutomation);
  EXPECT_FALSE(MagicanMenuObserver::ShouldShow(&profile_));
}

TEST_F(MagicanMenuVisibilityTest, OffTheRecordGuestAndNullStayHidden) {
  features_.InitAndEnableFeature(chrome::features::kMagicanNativeAutomation);
  Profile* otr = profile_.GetPrimaryOTRProfile(/*create_if_needed=*/true);
  EXPECT_FALSE(MagicanMenuObserver::ShouldShow(otr));

  TestingProfile::Builder builder;
  builder.SetGuestSession();
  std::unique_ptr<TestingProfile> guest = builder.Build();
  EXPECT_FALSE(MagicanMenuObserver::ShouldShow(guest.get()));
  EXPECT_FALSE(MagicanMenuObserver::ShouldShow(nullptr));
}

TEST(MagicanMenusTest, HostTokenParsing) {
  const std::string token(64, 'a');
  EXPECT_EQ(ParseHostToken(token + "\n"), token);
  EXPECT_EQ(ParseHostToken("  abc-DEF_123  "), "abc-DEF_123");
  EXPECT_FALSE(ParseHostToken(""));
  EXPECT_FALSE(ParseHostToken("   \n"));
  EXPECT_FALSE(ParseHostToken("abc\r\nx-evil: 1"));
  EXPECT_FALSE(ParseHostToken("abc def"));
  EXPECT_FALSE(ParseHostToken(std::string(257, 'a')));
}

}  // namespace
}  // namespace magican::menus
