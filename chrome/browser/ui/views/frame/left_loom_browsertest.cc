// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "base/test/run_until.h"
#include "base/test/scoped_feature_list.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "content/public/test/test_navigation_observer.h"
#include "ui/views/controls/webview/webview.h"
#include "url/gurl.h"

namespace magican {
namespace {

class LeftLoomBrowserTest : public InProcessBrowserTest {
 public:
  LeftLoomBrowserTest() {
    feature_list_.InitAndEnableFeature(chrome::features::kMagicanLeftLoom);
  }

 private:
  base::test::ScopedFeatureList feature_list_;
};

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest, DedicatedViewConfinesItsDocument) {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser());
  ASSERT_TRUE(view);
  auto* loom = view->left_loom_rail_for_testing();
  ASSERT_TRUE(loom);
  auto* contents = loom->web_contents();
  ASSERT_TRUE(contents);
  ASSERT_TRUE(content::WaitForLoadStop(contents));
  const GURL before = contents->GetLastCommittedURL();
  ASSERT_TRUE(chrome::IsPackagedMagicanUiUrl(before));
  EXPECT_EQ(before.path(), "/loom");
  EXPECT_EQ(before.query(), "left-loom=1");

  for (const GURL& target :
       {GURL("about:blank"), GURL("chrome-untrusted://magican-app/work")}) {
    content::TestNavigationObserver observer(contents);
    contents->GetController().LoadURLWithParams(
        content::NavigationController::LoadURLParams(target));
    observer.Wait();
    EXPECT_FALSE(observer.last_navigation_succeeded());
    EXPECT_EQ(contents->GetLastCommittedURL(), before);
  }
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest, LoomPeekKeepsPageBounds) {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser());
  ASSERT_TRUE(view);
  auto* loom = view->left_loom_rail_for_testing();
  ASSERT_TRUE(loom);
  auto* contents = loom->web_contents();
  ASSERT_TRUE(contents);
  ASSERT_TRUE(content::WaitForLoadStop(contents));
  ASSERT_TRUE(content::ExecJs(contents, "location.replace('#ready/still');"));
  ASSERT_TRUE(base::test::RunUntil([&] { return loom->GetVisible(); }));
  ASSERT_TRUE(content::ExecJs(contents, "location.replace('#fold/still');"));
  ASSERT_TRUE(base::test::RunUntil([&] { return loom->width() == 58; }));
  const auto before = view->GetContentsView()->bounds();

  view->SetLeftLoomPeekForTesting(true);
  ASSERT_TRUE(base::test::RunUntil([&] { return loom->width() > 58; }));
  EXPECT_EQ(before, view->GetContentsView()->bounds());

  view->SetLeftLoomPeekForTesting(false);
  ASSERT_TRUE(base::test::RunUntil([&] { return loom->width() == 58; }));
  EXPECT_EQ(before, view->GetContentsView()->bounds());
}

}  // namespace
}  // namespace magican
