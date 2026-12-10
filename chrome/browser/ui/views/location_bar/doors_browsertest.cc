// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/location_bar/doors_button.h"
#include "chrome/browser/ui/views/location_bar/doors_host.h"
#include "chrome/browser/ui/views/location_bar/location_bar_view.h"

#include "base/test/run_until.h"
#include "base/test/scoped_feature_list.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/side_panel/side_panel_entry.h"
#include "chrome/browser/ui/side_panel/side_panel_entry_key.h"
#include "chrome/browser/ui/side_panel/side_panel_ui.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/side_panel/magican/magican_side_panel_coordinator.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/ui_test_utils.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/focus/focus_manager.h"

namespace {

bool IsPanelDocument(const GURL& url) {
  return url.path() == "/thread" || url.path() == "/side-panel";
}

class DoorsButtonBrowserTest : public InProcessBrowserTest {
 public:
  DoorsButtonBrowserTest() {
    feature_list_.InitWithFeatures({},
                                   {chrome::features::kMagicanNativeAutomation,
                                    chrome::features::kMagicanLeftLoom});
  }

 private:
  base::test::ScopedFeatureList feature_list_;
};

// The verb feature is off, so CanUseMagicanVerbs is false on Mac and Linux.
// The Doors button is still on a normal window, and a popup does not get it.
IN_PROC_BROWSER_TEST_F(DoorsButtonBrowserTest, ButtonWithoutVerbFeature) {
  BrowserView* browser_view = BrowserView::GetBrowserViewForBrowser(browser());
  ASSERT_TRUE(browser_view);
  LocationBarView* bar = browser_view->GetLocationBarView();
  ASSERT_TRUE(bar);
  views::LabelButton* button = bar->doors_button_for_testing();
  ASSERT_TRUE(button);
  EXPECT_TRUE(button->GetVisible());
  EXPECT_EQ(button->GetID(), magican::kDoorsButtonViewId);
  EXPECT_EQ(button->GetText(), u"Doors");
  EXPECT_FALSE(bar->has_magican_verb_chip_for_testing());

  BrowserWindowCreateParams params(BrowserWindowInterface::Type::TYPE_POPUP,
                                   browser()->GetProfile(),
                                   /*from_user_gesture=*/true);
  BrowserWindowInterface* popup = CreateBrowserWindow(std::move(params));
  ASSERT_TRUE(popup);
  BrowserView* popup_view = BrowserView::GetBrowserViewForBrowser(popup);
  ASSERT_TRUE(popup_view);
  LocationBarView* popup_bar = popup_view->GetLocationBarView();
  ASSERT_TRUE(popup_bar);
  EXPECT_EQ(popup_bar->doors_button_for_testing(), nullptr);
  if (views::Widget* widget = popup_view->GetWidget()) {
    widget->CloseNow();
  }
}

class DoorsHostBrowserTest : public InProcessBrowserTest {
 protected:
  void ShowPanel() {
    SidePanelUI* panel = SidePanelUI::From(browser());
    ASSERT_TRUE(panel);
    panel->Show(SidePanelEntry::Key(SidePanelEntry::Id::kMagican));
    coordinator_ = MagicanSidePanelCoordinator::From(browser());
    ASSERT_TRUE(coordinator_);
    ASSERT_TRUE(base::test::RunUntil([this] {
      return IsPanelDocument(coordinator_->CommittedPanelUrlForTesting());
    }));
  }

  raw_ptr<MagicanSidePanelCoordinator> coordinator_ = nullptr;
};

// From an ordinary http tab. Cold: the packaged document commits and the
// open panel keeps its Thread or /side-panel URL. Close returns focus.
IN_PROC_BROWSER_TEST_F(DoorsHostBrowserTest, SimpleDocumentLeavesThePanel) {
  ASSERT_TRUE(embedded_test_server()->Start());
  const GURL page = embedded_test_server()->GetURL("/title1.html");
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), page));
  ShowPanel();
  const GURL panel_before = coordinator_->CommittedPanelUrlForTesting();
  ASSERT_TRUE(IsPanelDocument(panel_before));

  BrowserView* browser_view = BrowserView::GetBrowserViewForBrowser(browser());
  ASSERT_TRUE(browser_view);
  views::FocusManager* focus = browser_view->GetWidget()->GetFocusManager();
  views::View* focused = focus ? focus->GetFocusedView() : nullptr;
  views::ViewTracker tracker(focused);

  magican::DoorsHost::Show(browser());
  magican::DoorsHost* host = magican::DoorsHost::GetForTesting(browser());
  ASSERT_TRUE(host);
  EXPECT_EQ(host->document_url_for_testing().path(), "/doors");
  EXPECT_TRUE(host->document_url_for_testing().ref().empty());
  content::WebContents* doors = host->web_contents_for_testing();
  ASSERT_TRUE(doors);
  ASSERT_TRUE(content::WaitForLoadStop(doors));
  EXPECT_EQ(magican::DoorsHost::kFrameName,
            content::EvalJs(doors, "window.name"));
  EXPECT_TRUE(chrome::IsPackagedMagicanUiUrl(doors->GetLastCommittedURL()));
  EXPECT_EQ(doors->GetLastCommittedURL().path(), "/doors");
  EXPECT_EQ(doors->GetLastCommittedURL().ref().find("focus-loom"),
            std::string::npos);
  EXPECT_EQ(coordinator_->CommittedPanelUrlForTesting(), panel_before);
  EXPECT_EQ(browser()->GetTabStripModel()->GetActiveWebContents()->GetLastCommittedURL(),
            page);

  host->CloseForTesting();
  EXPECT_EQ(magican::DoorsHost::GetForTesting(browser()), nullptr);
  EXPECT_TRUE(browser_view->GetWidget()->IsActive());
  if (focused) {
    EXPECT_EQ(focus->GetFocusedView(), tracker.view());
  }
  EXPECT_EQ(coordinator_->CommittedPanelUrlForTesting(), panel_before);
}

// A route opens a new Magican tab and leaves the http tab and the panel.
// A later focus-loom is the one path that moves the panel to /loom.
IN_PROC_BROWSER_TEST_F(DoorsHostBrowserTest, RouteThenTrustedWorkFocusesLoom) {
  ASSERT_TRUE(embedded_test_server()->Start());
  const GURL page = embedded_test_server()->GetURL("/title1.html");
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), page));
  ShowPanel();
  const GURL panel_before = coordinator_->CommittedPanelUrlForTesting();

  magican::DoorsHost::Show(browser());
  magican::DoorsHost* host = magican::DoorsHost::GetForTesting(browser());
  ASSERT_TRUE(host);
  content::WebContents* doors = host->web_contents_for_testing();
  ASSERT_TRUE(doors);
  ASSERT_TRUE(content::WaitForLoadStop(doors));

  const int tabs_before = browser()->GetTabStripModel()->count();
  ASSERT_TRUE(content::ExecJs(
      doors, "location.assign('#open=' + encodeURIComponent('/work'));"));
  ASSERT_TRUE(base::test::RunUntil([this, tabs_before] {
    return browser()->GetTabStripModel()->count() > tabs_before;
  }));
  EXPECT_EQ(coordinator_->CommittedPanelUrlForTesting(), panel_before);
  bool http_tab_remains = false;
  TabStripModel* model = browser()->GetTabStripModel();
  for (int i = 0; i < model->count(); ++i) {
    tabs::TabInterface* tab = model->GetTabAtIndex(i);
    content::WebContents* contents = tab ? tab->GetContents() : nullptr;
    if (contents && contents->GetLastCommittedURL() == page) {
      http_tab_remains = true;
    }
  }
  EXPECT_TRUE(http_tab_remains);

  ASSERT_TRUE(content::ExecJs(doors, "location.assign('#focus-loom');"));
  ASSERT_TRUE(base::test::RunUntil([this] {
    return coordinator_->CommittedPanelUrlForTesting().path() == "/loom";
  }));
  EXPECT_TRUE(chrome::IsPackagedMagicanUiUrl(
      coordinator_->CommittedPanelUrlForTesting()));
}

}  // namespace
