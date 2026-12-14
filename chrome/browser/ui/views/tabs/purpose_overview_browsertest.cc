// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <string>

#include "base/json/json_reader.h"
#include "base/run_loop.h"
#include "base/test/run_until.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/purposes/purpose_strip.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#if BUILDFLAG(IS_MAC)
#include "base/test/scoped_feature_list.h"
#include "chrome/browser/magican/purposes/cluster_loose_tabs.h"
#include "chrome/browser/tab_group_sync/tab_group_sync_service_factory.h"
#include "chrome/browser/ui/tabs/saved_tab_groups/tab_group_sync_service_initialized_observer.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/common/magican_features.h"
#include "chrome/test/base/ui_test_utils.h"
#include "ui/base/window_open_disposition.h"
#endif
#include "chrome/browser/ui/views/bubble/webui_bubble_dialog_view.h"
#include "chrome/browser/ui/views/bubble/webui_bubble_manager.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/tab_search_bubble_host.h"
#include "chrome/browser/ui/views/tabs/purpose_chip_row.h"
#include "chrome/browser/ui/views/tabs/tab_overview_host.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/sessions/content/session_tab_helper.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "ui/views/focus/focus_manager.h"

namespace {

class PurposeOverviewBrowserTest : public InProcessBrowserTest {
 protected:
  BrowserView* browser_view() {
    return BrowserView::GetBrowserViewForBrowser(browser());
  }
};

IN_PROC_BROWSER_TEST_F(PurposeOverviewBrowserTest,
                       ChipOpensOverviewAndCloseReturnsFocus) {
  BrowserView* view = browser_view();
  ASSERT_TRUE(view);
  EXPECT_TRUE(view->GetViewByID(magican::kPurposeChipRowViewId));

  views::FocusManager* focus = view->GetWidget()->GetFocusManager();
  ASSERT_TRUE(focus);
  views::View* focused_before = focus->GetFocusedView();

  magican::TabOverviewHost::Show(browser());
  magican::TabOverviewHost* host =
      magican::TabOverviewHost::GetForTesting(browser());
  ASSERT_TRUE(host);
  const GURL& url = host->document_url_for_testing();
  EXPECT_NE(url.spec().find("tab-overview"), std::string::npos);
  EXPECT_EQ(url.ref().find("confirm-loose"), std::string::npos);
  EXPECT_EQ(magican::purposes::ParseOverviewFragment(url.ref()).kind,
            magican::purposes::OverviewRequestKind::kOpen);

  host->CloseForTesting();
  EXPECT_EQ(nullptr, magican::TabOverviewHost::GetForTesting(browser()));
  EXPECT_TRUE(view->GetWidget()->IsActive());
  if (focused_before) {
    EXPECT_EQ(focused_before, focus->GetFocusedView());
  }
}

#if BUILDFLAG(IS_MAC)
IN_PROC_BROWSER_TEST_F(PurposeOverviewBrowserTest,
                       OnlyTheNativeOverviewReceivesOverviewPresentation) {
  magican::TabOverviewHost::Show(browser());
  auto* host = magican::TabOverviewHost::GetForTesting(browser());
  ASSERT_TRUE(host);
  auto* overview = host->web_contents();
  ASSERT_TRUE(overview);
  ASSERT_TRUE(content::WaitForLoadStop(overview));

  constexpr char kReadIdentity[] = R"JS(
    new Promise(resolve => {
      function read() {
        const host = window.magicanHost;
        if (typeof host?.workspaceIdentity !== 'function') return;
        removeEventListener('magicanhostready', read);
        host.workspaceIdentity().then(reply => resolve(
            [reply.ok, reply.required, reply.bound, reply.nativeView ?? '',
             typeof host.workspaceFetch, typeof host.credentialStatus].join(',')));
      }
      addEventListener('magicanhostready', read);
      read();
    })
  )JS";
  EXPECT_EQ("true,true,false,tab-overview,undefined,undefined",
            content::EvalJs(overview, kReadIdentity));

  const GURL address = host->document_url_for_testing();
  host->CloseForTesting();
  auto* tab = browser()->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(content::NavigateToURL(tab, address));
  EXPECT_FALSE(
      magican::purposes::IsOwnedOverviewDocument(*tab->GetPrimaryMainFrame()));
}
#endif

IN_PROC_BROWSER_TEST_F(PurposeOverviewBrowserTest,
                       SelectingOverviewTabActivatesItAndClosesOverview) {
  TabStripModel* tabs = browser()->GetTabStripModel();
  content::WebContents* target = tabs->GetActiveWebContents();
  ASSERT_TRUE(target);
  chrome::AddTabAt(browser(), GURL("about:blank"), -1, /*foreground=*/true);
  ASSERT_NE(target, tabs->GetActiveWebContents());

  magican::TabOverviewHost::Show(browser());
  magican::TabOverviewHost* host =
      magican::TabOverviewHost::GetForTesting(browser());
  ASSERT_TRUE(host);
  content::WebContents* overview = host->web_contents();
  ASSERT_TRUE(overview);
  ASSERT_TRUE(content::WaitForLoadStop(overview));

  const std::string fragment =
      "focus:" + std::to_string(sessions::SessionTabHelper::IdForTab(target).id());
  GURL::Replacements replacements;
  replacements.SetRefStr(fragment);
  content::NavigationController::LoadURLParams params(
      host->document_url_for_testing().ReplaceComponents(replacements));
  overview->GetController().LoadURLWithParams(params);

  ASSERT_TRUE(base::test::RunUntil([&] {
    return !magican::TabOverviewHost::GetForTesting(browser());
  }));
  EXPECT_EQ(target, tabs->GetActiveWebContents());
  EXPECT_TRUE(browser_view()->GetWidget()->IsActive());
}

IN_PROC_BROWSER_TEST_F(PurposeOverviewBrowserTest,
                       TabSearchKeepsItsListsAndCanOpenOverview) {
  TabSearchBubbleHost* search = browser_view()->GetTabSearchBubbleHost();
  ASSERT_TRUE(search);
  WebUIBubbleManager* manager = search->webui_bubble_manager_for_testing();
  ASSERT_TRUE(manager);
  search->ShowTabSearchBubble();
  WebUIBubbleDialogView* bubble = manager->bubble_view_for_testing().get();
  ASSERT_TRUE(bubble);
  bubble->ShowUI();

  auto* wrapper = bubble->get_contents_wrapper_for_testing();
  ASSERT_TRUE(wrapper);
  content::WebContents* contents = wrapper->web_contents();
  ASSERT_TRUE(contents);
  ASSERT_TRUE(content::WaitForLoadStop(contents));

  const char kProbe[] = R"JS(
    new Promise((resolve) => {
      const started = Date.now();
      const tick = () => {
        const app = document.querySelector('tab-search-app');
        const page = app && app.shadowRoot &&
            app.shadowRoot.querySelector('tab-search-page');
        const root = page && page.shadowRoot;
        const searchInput = root && root.getElementById('searchInput');
        const tabsList = root && root.getElementById('tabsList');
        const overview = root && root.getElementById('purposeOverview');
        if (searchInput && tabsList && overview && window.loadTimeData) {
          resolve(JSON.stringify({
            overview: overview.textContent.trim(),
            search: loadTimeData.getString('searchTabs'),
            close: loadTimeData.getString('closeTab'),
            media: loadTimeData.getString('mediaTabs'),
            recent: loadTimeData.getString('recentlyClosed'),
          }));
          return;
        }
        if (Date.now() - started > 5000) {
          resolve('');
          return;
        }
        setTimeout(tick, 50);
      };
      tick();
    })
  )JS";
  const std::string payload = content::EvalJs(contents, kProbe).ExtractString();
  const std::optional<base::DictValue> parsed =
      base::JSONReader::ReadDict(payload, base::JSON_PARSE_RFC);
  ASSERT_TRUE(parsed);
  const std::string* overview = parsed->FindString("overview");
  const std::string* search_label = parsed->FindString("search");
  const std::string* close_label = parsed->FindString("close");
  const std::string* media_label = parsed->FindString("media");
  const std::string* recent_label = parsed->FindString("recent");
  ASSERT_TRUE(overview);
  ASSERT_TRUE(search_label);
  ASSERT_TRUE(close_label);
  ASSERT_TRUE(media_label);
  ASSERT_TRUE(recent_label);
  EXPECT_EQ(*overview, "Tab overview");
  EXPECT_FALSE(search_label->empty());
  EXPECT_FALSE(close_label->empty());
  EXPECT_FALSE(media_label->empty());
  EXPECT_FALSE(recent_label->empty());

  ASSERT_TRUE(content::ExecJs(contents, "chrome.send('openTabOverview');"));
  base::RunLoop().RunUntilIdle();
  EXPECT_NE(nullptr, magican::TabOverviewHost::GetForTesting(browser()));
  EXPECT_NE(nullptr, manager->GetBubbleWidget());
}

#if BUILDFLAG(IS_MAC)
class LooseFilingOverviewTest : public InProcessBrowserTest {
 public:
  LooseFilingOverviewTest() {
    feature_list_.InitAndEnableFeature(chrome::features::kMagicanPhase3);
  }

  void SetUpOnMainThread() override {
    InProcessBrowserTest::SetUpOnMainThread();
    ASSERT_TRUE(embedded_test_server()->Start());
    auto observer =
        std::make_unique<tab_groups::TabGroupSyncServiceInitializedObserver>(
            tab_groups::TabGroupSyncServiceFactory::GetForProfile(
                browser()->GetProfile()));
    observer->Wait();
    const GURL first = embedded_test_server()->GetURL("/title1.html");
    const GURL second = embedded_test_server()->GetURL("/title2.html");
    ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), first));
    ui_test_utils::NavigateToURLWithDisposition(
        browser(), second, WindowOpenDisposition::kNewForegroundTab,
        ui_test_utils::BROWSER_TEST_WAIT_FOR_LOAD_STOP);
  }

  void TearDownOnMainThread() override {
    magican::purposes::HoldLooseFilingForTest(false);
    InProcessBrowserTest::TearDownOnMainThread();
  }

 private:
  base::test::ScopedFeatureList feature_list_;
};

std::optional<base::DictValue> FilingSnapshot(magican::TabOverviewHost* host) {
  const std::optional<std::string> json =
      magican::purposes::OverviewSnapshotJson(
          host->document_url_for_testing().ref());
  if (!json) {
    return std::nullopt;
  }
  return base::JSONReader::ReadDict(*json, base::JSON_PARSE_RFC);
}

void ExpectInProgress(const base::DictValue& snapshot) {
  EXPECT_FALSE(snapshot.FindBool("fileLoose").value_or(true));
  const std::string* reason = snapshot.FindString("fileLooseReason");
  ASSERT_TRUE(reason);
  EXPECT_EQ(*reason, "Filing matches is already in progress.");
}

IN_PROC_BROWSER_TEST_F(LooseFilingOverviewTest,
                       PendingFilingRepublishesAfterFailure) {
  magican::purposes::HoldLooseFilingForTest(true);
  magican::TabOverviewHost::Show(browser());
  magican::TabOverviewHost* host =
      magican::TabOverviewHost::GetForTesting(browser());
  ASSERT_TRUE(host);
  EXPECT_TRUE(magican::purposes::CanClusterLooseTabs(
      *browser()->GetTabStripModel()));
  host->ConfirmLooseForTesting();
  std::optional<base::DictValue> pending = FilingSnapshot(host);
  ASSERT_TRUE(pending);
  ExpectInProgress(*pending);

  magican::purposes::CompleteLooseFilingForTest(*browser()->GetTabStripModel(),
                                                std::nullopt);
  EXPECT_EQ(host, magican::TabOverviewHost::GetForTesting(browser()));
  std::optional<base::DictValue> failed = FilingSnapshot(host);
  ASSERT_TRUE(failed);
  const std::string* reason = failed->FindString("fileLooseReason");
  ASSERT_TRUE(reason);
  EXPECT_NE(*reason, "Filing matches is already in progress.");
  EXPECT_TRUE(failed->FindBool("fileLoose").value_or(false));
  EXPECT_TRUE(browser()
                  ->GetTabStripModel()
                  ->group_model()
                  ->ListTabGroups()
                  .empty());
}

IN_PROC_BROWSER_TEST_F(LooseFilingOverviewTest,
                       PendingFilingRepublishesAfterSuccess) {
  magican::purposes::HoldLooseFilingForTest(true);
  magican::TabOverviewHost::Show(browser());
  magican::TabOverviewHost* host =
      magican::TabOverviewHost::GetForTesting(browser());
  ASSERT_TRUE(host);
  EXPECT_TRUE(magican::purposes::CanClusterLooseTabs(
      *browser()->GetTabStripModel()));
  host->ConfirmLooseForTesting();
  std::optional<base::DictValue> pending = FilingSnapshot(host);
  ASSERT_TRUE(pending);
  ExpectInProgress(*pending);

  magican::purposes::CompleteLooseFilingForTest(
      *browser()->GetTabStripModel(),
      magican::purposes::LooseTabClusters{{0, 1}});
  EXPECT_EQ(host, magican::TabOverviewHost::GetForTesting(browser()));
  std::optional<base::DictValue> done = FilingSnapshot(host);
  ASSERT_TRUE(done);
  const std::string* reason = done->FindString("fileLooseReason");
  ASSERT_TRUE(reason);
  EXPECT_NE(*reason, "Filing matches is already in progress.");
  EXPECT_FALSE(browser()
                   ->GetTabStripModel()
                   ->group_model()
                   ->ListTabGroups()
                   .empty());
}
#endif

}  // namespace
