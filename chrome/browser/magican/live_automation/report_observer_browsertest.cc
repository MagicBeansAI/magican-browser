// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/report_observer.h"

#include <chrono>
#include <vector>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/test/bind.h"
#include "base/test/run_until.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/tab_list/tab_list_interface.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "url/gurl.h"

namespace magican::live_automation {
namespace {

using Scope = ReportObserver::Scope;
constexpr Scope kOwner{{7, 11}, 12, 13, 14, 15, 16, 17, 18};

class ReportObserverBrowserTest : public InProcessBrowserTest {};

IN_PROC_BROWSER_TEST_F(ReportObserverBrowserTest, ObserveReplaceAndRevoke) {
  embedded_test_server()->ServeFilesFromSourceDirectory(
      "chrome/browser/magican/live_automation/testdata");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab()->GetContents();
  const auto url = embedded_test_server()->GetURL("/reports.html");
  ASSERT_TRUE(content::NavigateToURL(tab, url));
  bool retired = false;
  std::vector<base::DictValue> frames;
  ReportObserver observer(
      *tab, kOwner, std::chrono::steady_clock::now() + std::chrono::seconds(30),
      "liveBrowserPreview.v1", "1234567890abcdef1234567890abcdef",
      base::BindLambdaForTesting([&](content::WebContents& page, Scope scope) {
        return &page == tab && page.GetLastCommittedURL() == url &&
               scope == kOwner;
      }),
      base::BindLambdaForTesting([&](Scope scope, std::string bytes) {
        auto frame = base::JSONReader::ReadDict(bytes, base::JSON_PARSE_RFC);
        if (!frame || scope != kOwner) {
          return false;
        }
        frames.push_back(std::move(*frame));
        return true;
      }),
      base::BindLambdaForTesting([&] { retired = true; }));

  ASSERT_TRUE(base::test::RunUntil([&] { return retired || !frames.empty(); }));
  ASSERT_FALSE(retired);
  ASSERT_EQ(frames.size(), 1u);
  const auto* first = frames.front().FindStringByDottedPath("select.step");
  ASSERT_TRUE(first);
  EXPECT_EQ(*first, "edit");

  // Drive the fixture independently while the first preview remains held.
  ASSERT_TRUE(content::ExecJs(tab, R"(
    const field = document.querySelector('input');
    field.value = 'Q4';
    field.dispatchEvent(new Event('input'));
    window.reportFixture.complete(window.reportFixture.generation);
  )"));
  ASSERT_TRUE(base::test::RunUntil([&] { return retired || frames.size() >= 2; }));
  ASSERT_FALSE(retired);
  ASSERT_TRUE(frames[1].FindDict("cancel"));
  EXPECT_EQ(observer.Receive(kOwner,
                R"({"cancelled":{"session":"1234567890abcdef1234567890abcdef","request":"1"}})"),
            DecisionPreview::Result::kStale);
  ASSERT_TRUE(base::test::RunUntil([&] { return retired || frames.size() >= 3; }));
  ASSERT_FALSE(retired);
  const auto* next = frames[2].FindStringByDottedPath("select.step");
  ASSERT_TRUE(next);
  EXPECT_EQ(*next, "activate");
  ASSERT_TRUE(content::ExecJs(tab, "window.reportFixture.replace()"));
  ASSERT_TRUE(base::test::RunUntil([&] { return retired || frames.size() >= 4; }));
  ASSERT_FALSE(retired);
  const auto* cancelled = frames[3].FindDict("cancel");
  ASSERT_TRUE(cancelled);
  auto ack = base::WriteJson(base::DictValue().Set("cancelled", cancelled->Clone()));
  ASSERT_TRUE(ack);
  ASSERT_EQ(observer.Receive(kOwner, *ack), DecisionPreview::Result::kStale);
  ASSERT_TRUE(base::test::RunUntil([&] { return retired || frames.size() >= 5; }));
  ASSERT_FALSE(retired);
  const auto* replacement = frames[4].FindDict("select");
  ASSERT_TRUE(replacement);
  const auto* original = frames[2].FindStringByDottedPath("select.handle");
  ASSERT_TRUE(original);
  ASSERT_TRUE(replacement->FindString("handle"));
  EXPECT_NE(*original, *replacement->FindString("handle"));
  auto reply = base::WriteJson(base::DictValue().Set("matched", replacement->Clone()));
  ASSERT_TRUE(reply);
  ASSERT_EQ(observer.Receive(kOwner, *reply), DecisionPreview::Result::kMatched);
  // Invalidate while the real renderer hit-test reply is outstanding. The
  // exact wire match must never be sufficient for a verified result.
  EXPECT_FALSE(observer.VerifiedMatch());
  SetNoAiTab(tab, true);
  EXPECT_FALSE(observer.VerifiedMatch());
  EXPECT_TRUE(retired);
  EXPECT_EQ(observer.Receive(kOwner, "{}"), DecisionPreview::Result::kIgnored);
  EXPECT_EQ(content::EvalJs(tab, "window.reportFixture.activations"), 0);
}

}  // namespace
}  // namespace magican::live_automation
