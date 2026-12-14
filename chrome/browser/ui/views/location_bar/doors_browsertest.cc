// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "base/test/run_until.h"
#include "base/test/scoped_feature_list.h"
#include "build/build_config.h"
#include "chrome/browser/ui/views/location_bar/doors_button.h"
#include "chrome/browser/ui/views/location_bar/doors_host.h"
#include "chrome/browser/ui/views/location_bar/location_bar_view.h"
#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/startup/doors_document.h"
#include "chrome/browser/ui/browser_init_state.h"
#endif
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
// The Home entry is still on a normal window, and a popup does not get it.
IN_PROC_BROWSER_TEST_F(DoorsButtonBrowserTest, ButtonWithoutVerbFeature) {
  BrowserView* browser_view = BrowserView::GetBrowserViewForBrowser(browser());
  ASSERT_TRUE(browser_view);
  LocationBarView* bar = browser_view->GetLocationBarView();
  ASSERT_TRUE(bar);
  views::LabelButton* button = bar->doors_button_for_testing();
  ASSERT_TRUE(button);
  EXPECT_TRUE(button->GetVisible());
  EXPECT_EQ(button->GetID(), magican::kDoorsButtonViewId);
  EXPECT_EQ(button->GetText(), u"Home");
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
 public:
  DoorsHostBrowserTest() {
    // These tests exercise the legacy Magican panel host; on the floor the
    // kMagican side-panel entry is retired.
    feature_list_.InitAndDisableFeature(chrome::features::kMagicanComposerBar);
  }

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

 private:
  base::test::ScopedFeatureList feature_list_;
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
  EXPECT_EQ(host->document_url_for_testing().path(), "/home");
  EXPECT_TRUE(host->document_url_for_testing().ref().empty());
  content::WebContents* doors = host->web_contents_for_testing();
  ASSERT_TRUE(doors);
  ASSERT_TRUE(content::WaitForLoadStop(doors));
  EXPECT_EQ(magican::DoorsHost::kFrameName,
            content::EvalJs(doors, "window.name"));
  EXPECT_TRUE(chrome::IsPackagedMagicanUiUrl(doors->GetLastCommittedURL()));
  EXPECT_EQ(doors->GetLastCommittedURL().path(), "/home");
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

// A Home route stays in its native host; the active browser tab and side panel
// remain where the user left them.
IN_PROC_BROWSER_TEST_F(DoorsHostBrowserTest, HomeRouteKeepsActiveBrowserTab) {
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
  ASSERT_TRUE(content::ExecJs(doors, "location.assign('/work');"));
  ASSERT_TRUE(base::test::RunUntil([host] {
    return host->web_contents_for_testing()->GetVisibleURL().path() == "/work";
  }));
  EXPECT_EQ(browser()->GetTabStripModel()->count(), tabs_before);
  EXPECT_EQ(coordinator_->CommittedPanelUrlForTesting(), panel_before);
  EXPECT_EQ(
      browser()->GetTabStripModel()->GetActiveWebContents()->GetLastCommittedURL(),
      page);
}

#if BUILDFLAG(IS_MAC)
IN_PROC_BROWSER_TEST_F(DoorsHostBrowserTest, HomeUsesTheNativeDoorsOwner) {
  constexpr char kReadIdentity[] = R"JS(
    new Promise(resolve => {
      function read() {
        const host = window.magicanHost;
        if (typeof host?.workspaceIdentity !== 'function') return;
        removeEventListener('magicanhostready', read);
        host.workspaceIdentity().then(reply => resolve(
            [reply.ok, reply.required, reply.bound,
             typeof host.workspaceFetch, typeof host.credentialStatus].join(',')));
      }
      addEventListener('magicanhostready', read);
      read();
    })
  )JS";

  auto* tab = browser()->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(content::NavigateToURL(
      tab, GURL(chrome::kPackagedMagicanUiOrigin).Resolve("/home")));
  ASSERT_TRUE(content::ExecJs(tab, "window.name = 'magican-doors';"));
  EXPECT_EQ(nullptr, magican::startup::DoorsOwnerForDocument(
                         *tab->GetPrimaryMainFrame()));

  magican::DoorsHost::Show(browser());
  auto* host = magican::DoorsHost::GetForTesting(browser());
  ASSERT_TRUE(host);
  auto* contents = host->web_contents_for_testing();
  ASSERT_TRUE(contents);
  ASSERT_TRUE(content::WaitForLoadStop(contents));
  EXPECT_EQ(browser(), magican::startup::DoorsOwnerForDocument(
                           *contents->GetPrimaryMainFrame()));
  EXPECT_EQ("true,false,false,undefined,undefined",
            content::EvalJs(contents, kReadIdentity));

  auto* init = BrowserInitState::From(browser());
  ASSERT_TRUE(init);
  ASSERT_TRUE(
      init->RestoreImportedMagicanWorkspace({.principal = "owner",
                                             .workspace_id = "review",
                                             .sign_in_set_id = "personal",
                                             .generation = "current"}));
  ASSERT_TRUE(base::test::RunUntil(
      [this] { return !magican::DoorsHost::GetForTesting(browser()); }));

  magican::DoorsHost::Show(browser());
  auto* fenced_host = magican::DoorsHost::GetForTesting(browser());
  ASSERT_TRUE(fenced_host);
  auto* fenced_contents = fenced_host->web_contents_for_testing();
  ASSERT_TRUE(fenced_contents);
  ASSERT_TRUE(content::WaitForLoadStop(fenced_contents));
  EXPECT_EQ("true,true,false,undefined,undefined",
            content::EvalJs(fenced_contents, kReadIdentity));
}
#endif

}  // namespace
