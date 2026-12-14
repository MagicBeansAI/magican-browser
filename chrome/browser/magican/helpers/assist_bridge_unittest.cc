// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/assist_bridge.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/uuid.h"
#include "chrome/browser/magican/helpers/assist_generate.h"
#include "chrome/browser/magican/helpers/desktop_duties.h"
#include "content/public/test/browser_task_environment.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::helpers {
namespace {

constexpr int kTabId = 12;
constexpr char kDocument[] = "pinned-browser-document";
constexpr char kOrigin[] = "https://article.test";
constexpr char kPageUrl[] = "https://article.test/essay";
constexpr char kFrameUrl[] = "https://chapter.test/excerpt";
constexpr char kBrowser[] = "browser-instance";
constexpr char kDeliveryReceipt[] = "131e90d1-25bb-4adb-8dcf-dd0fb3bc80fb";

base::DictValue CatalogState(std::string_view state,
                             std::string_view action,
                             std::string_view intent,
                             bool screenshot) {
  return base::DictValue()
      .Set("id", state)
      .Set("actions", base::ListValue().Append(
                          base::DictValue()
                              .Set("id", action)
                              .Set("label", action)
                              .Set("intent", intent)
                              .Set("opensHud", false)
                              .Set("requiresScreenshot", screenshot)));
}

class AssistBridgeTest : public testing::Test {
 protected:
  void SetUp() override { PublishDesktopDutyQueue(queue_); }
  void TearDown() override { PublishDesktopDutyQueue(nullptr); }

  void Generate(std::string_view state,
                std::string_view action,
                std::string_view text,
                std::string_view frame_url,
                std::optional<bool> helper_accepts = std::nullopt) {
    const std::string presentation = queue_->BeginAssistPresentation();
    // Same fields returned by TakeContextualAssistMenuProbe for a native
    // Ask menu. The helper command carries none of these fields.
    auto probe = base::DictValue()
                     .Set("tabId", kTabId)
                     .Set("tabTitle", "An essay")
                     .Set("tabUrl", kPageUrl)
                     .Set("frameUrl", frame_url)
                     .Set("documentId", kDocument)
                     .Set("documentOrigin", kOrigin)
                     .Set("browser", kBrowser)
                     .Set("state", state);
    if (!text.empty()) {
      probe.Set("contextText", text);
    }
    ASSERT_TRUE(queue_->InstallAssistProbe(presentation, std::move(probe)));

    const std::string id = base::Uuid::GenerateRandomV4().AsLowercaseString();
    auto helper_event = MakeAssistGenerateEvent(
        "invoke_contextual_assist_action", queue_->SurfaceLease(true),
        presentation, id, action, "active", "Be concise");
    ASSERT_TRUE(helper_event);
    auto encoded = Encode(*helper_event);
    ASSERT_TRUE(encoded);
    ASSERT_EQ(encoded->back(), '\0');
    encoded->pop_back();
    auto incoming = Decode(*encoded);
    ASSERT_TRUE(incoming);

    AssistGenerateServices services{
        base::BindOnce(&AssistBridgeTest::Connect, base::Unretained(this)),
        base::BindOnce(&AssistBridgeTest::IsCurrent, base::Unretained(this)),
        base::BindOnce(&AssistBridgeTest::Capture, base::Unretained(this))};
    DispatchDesktopAssistEvent(
        *incoming, base::BindOnce(&RunAssistGenerate, std::move(services)));
    tasks_.RunUntilIdle();

    auto completed = queue_->Take();
    ASSERT_TRUE(completed);
    EXPECT_EQ(kAssistComplete, completed->method);
    ASSERT_TRUE(completed->body.FindString("id"));
    EXPECT_EQ(id, *completed->body.FindString("id"));
    ASSERT_TRUE(completed->body.FindString("presentation"));
    EXPECT_EQ(presentation, *completed->body.FindString("presentation"));
    if (const auto* result = completed->body.FindDict("result")) {
      result_ = result->Clone();
    }

    EXPECT_EQ(0, delivery_count_);
    if (helper_accepts.has_value()) {
      ASSERT_TRUE(completed->reply);
      std::move(completed->reply)
          .Run({200, base::DictValue().Set("accepted", *helper_accepts)});
      tasks_.RunUntilIdle();
    } else {
      EXPECT_FALSE(completed->reply);
    }
    queue_->BeginAssistPresentation();
    EXPECT_FALSE(queue_->TakeAssistRequest(*incoming));
  }

  void ExpectDraft() {
    ASSERT_TRUE(result_);
    ASSERT_TRUE(result_->FindString("draftText"));
    EXPECT_EQ("A draft.", *result_->FindString("draftText"));
    ASSERT_TRUE(posted_);
    ASSERT_TRUE(posted_->FindString("userPrompt"));
    EXPECT_EQ("Be concise", *posted_->FindString("userPrompt"));
  }

  std::string live_document_ = kDocument;
  std::optional<base::DictValue> posted_;
  std::optional<base::DictValue> result_;
  int checks_ = 0;
  int captures_ = 0;
  int delivery_count_ = 0;
  bool issue_receipt_ = false;

 private:
  AssistConnection Connect() {
    AssistFetch fetch = base::BindRepeating(&AssistBridgeTest::Fetch,
                                            base::Unretained(this));
    AssistStream stream = base::BindRepeating(
        [](AssistFetch fetch, std::string_view path, base::DictValue body,
           AssistDraftDelta) {
          EXPECT_EQ("/api/magician/v2/contextual-writing/actions/stream", path);
          return fetch.Run("/api/magician/v2/contextual-writing/actions",
                           std::move(body));
        },
        fetch);
    return {std::move(fetch), std::move(stream)};
  }

  std::optional<base::DictValue> Fetch(std::string_view path,
                                       std::optional<base::DictValue> body) {
    if (path == "/api/magician/v2/contextual-writing/catalog") {
      EXPECT_FALSE(body);
      return base::DictValue().Set(
          "states",
          base::ListValue()
              .Append(CatalogState("selection", "rewrite", "rewrite_selection",
                                   true))
              .Append(CatalogState("draft", "shorten", "shorten_draft", false))
              .Append(CatalogState("page-context", "summarize_page",
                                   "summarize_page", true)));
    }
    if (path == "/api/magician/v2/contextual-writing/deliveries") {
      ++delivery_count_;
      EXPECT_EQ(body, std::optional(
                          base::DictValue().Set("receipt", kDeliveryReceipt)));
      return base::DictValue().Set("delivered", true);
    }
    EXPECT_EQ("/api/magician/v2/contextual-writing/actions", path);
    EXPECT_TRUE(body);
    EXPECT_FALSE(posted_);
    posted_ = std::move(body);
    auto result = base::DictValue()
                      .Set("status", "draft_ready")
                      .Set("draftText", "A draft.");
    if (issue_receipt_) {
      result.Set("feedDeliveryReceipt", kDeliveryReceipt);
    }
    return result;
  }

  static void ExpectPinned(const ContextualAssistCaptureTarget& target) {
    EXPECT_EQ(kTabId, target.tab_id);
    EXPECT_EQ(kDocument, target.document_id);
    EXPECT_EQ(kOrigin, target.document_origin);
    EXPECT_EQ(kBrowser, target.browser);
  }

  bool IsCurrent(const ContextualAssistCaptureTarget& target) {
    ++checks_;
    ExpectPinned(target);
    return target.document_id == live_document_;
  }

  void Capture(ContextualAssistCaptureTarget target, AssistReply reply) {
    ++captures_;
    ExpectPinned(target);
    std::move(reply).Run(base::DictValue().Set("imageB64", "cG5n"));
  }

  content::BrowserTaskEnvironment tasks_;
  const scoped_refptr<DesktopDutyQueue> queue_ =
      base::MakeRefCounted<DesktopDutyQueue>("", "");
};

TEST_F(AssistBridgeTest, RewritesTextFromThePinnedSelectionFrame) {
  ASSERT_NO_FATAL_FAILURE(
      Generate("selection", "rewrite", "The selected paragraph.", kFrameUrl));
  ASSERT_NO_FATAL_FAILURE(ExpectDraft());
  EXPECT_EQ(1, checks_);
  EXPECT_EQ(1, captures_);
  EXPECT_TRUE(posted_->FindDict("screenshot"));
  const auto* context = posted_->FindDict("context");
  ASSERT_TRUE(context);
  ASSERT_TRUE(context->FindString("state"));
  EXPECT_EQ("selection", *context->FindString("state"));
  ASSERT_TRUE(context->FindString("contextText"));
  EXPECT_EQ("The selected paragraph.", *context->FindString("contextText"));
  ASSERT_TRUE(context->FindString("frameUrl"));
  EXPECT_EQ(kFrameUrl, *context->FindString("frameUrl"));
}

TEST_F(AssistBridgeTest, ShortensThePinnedDraftWithoutScreenCapture) {
  ASSERT_NO_FATAL_FAILURE(
      Generate("draft", "shorten", "The current draft.", kFrameUrl));
  ASSERT_NO_FATAL_FAILURE(ExpectDraft());
  EXPECT_EQ(1, checks_);
  EXPECT_EQ(0, captures_);
  EXPECT_FALSE(posted_->Find("screenshot"));
  const auto* context = posted_->FindDict("context");
  ASSERT_TRUE(context);
  ASSERT_TRUE(context->FindString("state"));
  EXPECT_EQ("draft", *context->FindString("state"));
  ASSERT_TRUE(context->FindString("contextText"));
  EXPECT_EQ("The current draft.", *context->FindString("contextText"));
}

TEST_F(AssistBridgeTest, CapturesAPinnedPageWithoutASelection) {
  ASSERT_NO_FATAL_FAILURE(
      Generate("page-context", "summarize_page", "", kPageUrl));
  ASSERT_NO_FATAL_FAILURE(ExpectDraft());
  EXPECT_EQ(1, checks_);
  EXPECT_EQ(1, captures_);
  const auto* context = posted_->FindDict("context");
  ASSERT_TRUE(context);
  ASSERT_TRUE(context->FindString("state"));
  EXPECT_EQ("page-context", *context->FindString("state"));
  EXPECT_EQ(false, context->FindBool("hasContextText"));
  const auto* screenshot = posted_->FindDict("screenshot");
  ASSERT_TRUE(screenshot);
  EXPECT_EQ(kTabId, screenshot->FindInt("browserTabId"));
  ASSERT_TRUE(screenshot->FindString("imageB64"));
  EXPECT_EQ("cG5n", *screenshot->FindString("imageB64"));
}

TEST_F(AssistBridgeTest, DeliversOnlyAfterTheHelperAcceptsTheResult) {
  issue_receipt_ = true;
  ASSERT_NO_FATAL_FAILURE(Generate("selection", "rewrite",
                                   "The selected paragraph.", kFrameUrl,
                                   /*helper_accepts=*/true));
  ASSERT_NO_FATAL_FAILURE(ExpectDraft());
  EXPECT_FALSE(result_->Find("feedDeliveryReceipt"));
  EXPECT_EQ(true, posted_->FindBool("prepareFeedDelivery"));
  EXPECT_EQ(1, delivery_count_);
}

TEST_F(AssistBridgeTest, DoesNotDeliverAResultRefusedByTheHelper) {
  issue_receipt_ = true;
  ASSERT_NO_FATAL_FAILURE(Generate("selection", "rewrite",
                                   "The selected paragraph.", kFrameUrl,
                                   /*helper_accepts=*/false));
  ASSERT_NO_FATAL_FAILURE(ExpectDraft());
  EXPECT_FALSE(result_->Find("feedDeliveryReceipt"));
  EXPECT_EQ(0, delivery_count_);
}

TEST(AssistBridgePresentation, RefusesALateRequestForANewerPresentation) {
  const std::string current = "11111111-1111-4111-8111-111111111111";
  const std::string previous = "22222222-2222-4222-8222-222222222222";
  const auto same = PresentationToDispatch(current, current);
  ASSERT_TRUE(same);
  EXPECT_EQ(current, *same);
  EXPECT_FALSE(PresentationToDispatch(current, previous));
  EXPECT_FALSE(PresentationToDispatch(current, " " + previous + " "));
  const auto chip = PresentationToDispatch(current, "");
  ASSERT_TRUE(chip);
  EXPECT_EQ(current, *chip);
  const auto padded = PresentationToDispatch("  " + current + " ", current);
  ASSERT_TRUE(padded);
  EXPECT_EQ(current, *padded);
  EXPECT_FALSE(PresentationToDispatch("", current));
  EXPECT_FALSE(PresentationToDispatch("   ", previous));
}

TEST_F(AssistBridgeTest, RefusesToCaptureOrWriteForAReplacedDocument) {
  live_document_ = "different-document";
  ASSERT_NO_FATAL_FAILURE(
      Generate("page-context", "summarize_page", "", kPageUrl));
  EXPECT_EQ(1, checks_);
  EXPECT_EQ(0, captures_);
  EXPECT_FALSE(posted_);
  EXPECT_FALSE(result_);
}

}  // namespace
}  // namespace magican::helpers
