// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/browser_automation_host.h"

#include <algorithm>
#include <utility>

#include "base/functional/bind.h"
#include "base/test/test_future.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/tab_list/tab_list_interface.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "url/gurl.h"

namespace magican::automation {

class BrowserAutomationHostBrowserTest : public InProcessBrowserTest {
 protected:
  void BeforeSnapshotValidation(BrowserAutomationHost& host,
                                base::OnceClosure closure) {
    host.before_snapshot_validation_for_testing_ = std::move(closure);
  }
};

IN_PROC_BROWSER_TEST_F(BrowserAutomationHostBrowserTest,
                       ReadsBackgroundTabWithoutSensitiveFieldsOrChildFrames) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->OpenTab(
      embedded_test_server()->GetURL("/title1.html"), 1, /*foreground=*/false);
  ASSERT_TRUE(tab);
  auto* contents = tab->GetContents();
  ASSERT_TRUE(content::WaitForLoadStop(contents));
  ASSERT_NE(content::Visibility::VISIBLE, contents->GetVisibility());
  ASSERT_TRUE(content::ExecJs(contents, R"(
    document.body.innerHTML = `
      <main>
        <h1>private-title-value</h1><button>private-label-value</button>
        <input type="password" value="private-password-value">
        <div data-private><table><tr><td>private</td></tr></table></div>
        <div contenteditable><nav>editable private</nav></div>
      </main>`;
    new Promise(resolve => {
      const frame = document.createElement('iframe');
      frame.onload = resolve;
      frame.srcdoc = '<article><a href="/">private frame</a></article>';
      document.body.append(frame);
    });
  )"));

  BrowserAutomationHost host;
  base::test::TestFuture<AutomationHost::SnapshotResult> snapshot;
  auto agent_host = content::DevToolsAgentHost::GetOrCreateFor(contents);
  ASSERT_FALSE(agent_host->IsAttached());
  host.ReadSnapshotStructure(tab->GetHandle().raw_value(),
                             snapshot.GetCallback());
  const auto& result = snapshot.Get();
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(base::DictValue()
                .Set("version", 1)
                .Set("roles",
                     base::ListValue().Append("main").Append("heading").Append(
                         "button"))
                .Set("truncated", false),
            result.value());
  EXPECT_FALSE(agent_host->IsAttached());
}

IN_PROC_BROWSER_TEST_F(BrowserAutomationHostBrowserTest,
                       DiscardsReplyWhenDocumentIsReplaced) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab();
  auto* contents = tab->GetContents();
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title1.html")));

  BrowserAutomationHost host;
  BeforeSnapshotValidation(
      host, base::BindOnce(
                [](content::WebContents* contents, GURL url) {
                  EXPECT_TRUE(content::NavigateToURL(contents, url));
                },
                contents, embedded_test_server()->GetURL("/title2.html")));
  base::test::TestFuture<AutomationHost::SnapshotResult> snapshot;
  host.ReadSnapshotStructure(tab->GetHandle().raw_value(),
                             snapshot.GetCallback());
  ASSERT_FALSE(snapshot.Get().has_value());
  EXPECT_EQ(AutomationHost::SnapshotError::kDocumentChanged,
            snapshot.Get().error());
}

IN_PROC_BROWSER_TEST_F(BrowserAutomationHostBrowserTest,
                       PrivacyRemovesKnownAutomationTarget) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab();
  auto* contents = tab->GetContents();
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title1.html")));
  BrowserAutomationHost host;
  auto target = content::DevToolsAgentHost::GetOrCreateFor(contents);
  ASSERT_TRUE(host.FindTarget(target->GetId()));
  ASSERT_TRUE(host.registry().Bind("test-lane", tab->GetHandle().raw_value()));

  SetNoAiTab(contents, true);
  EXPECT_FALSE(host.FindTarget(target->GetId()));
  EXPECT_FALSE(std::ranges::any_of(host.ListTabs(), [&](const TabTarget& item) {
    return item.target_id == target->GetId();
  }));
  const auto result = host.BindTab(
      "test-lane", sessions::SessionTabHelper::IdForTab(contents).id(), "");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(BindRefusal::kNoSuchTab, result.error());
  EXPECT_FALSE(host.registry().LaneOf(tab->GetHandle().raw_value()));
  EXPECT_EQ(contents, tab->GetContents());

  SetNoAiTab(contents, false);
  EXPECT_TRUE(host.FindTarget(target->GetId()));
  EXPECT_FALSE(host.registry().LaneOf(tab->GetHandle().raw_value()));
}

IN_PROC_BROWSER_TEST_F(BrowserAutomationHostBrowserTest,
                       PrivacyFlipDiscardsInFlightSnapshotAfterReenable) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab();
  auto* contents = tab->GetContents();
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title1.html")));

  BrowserAutomationHost host;
  BeforeSnapshotValidation(host, base::BindOnce(
                                     [](content::WebContents* contents) {
                                       SetNoAiTab(contents, true);
                                       SetNoAiTab(contents, false);
                                     },
                                     contents));
  base::test::TestFuture<AutomationHost::SnapshotResult> snapshot;
  host.ReadSnapshotStructure(tab->GetHandle().raw_value(),
                             snapshot.GetCallback());
  ASSERT_FALSE(snapshot.Get().has_value());
  EXPECT_EQ(AutomationHost::SnapshotError::kDocumentChanged,
            snapshot.Get().error());
}

}  // namespace magican::automation
