// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>
#include <string>
#include <utility>

#include "base/memory/ref_counted.h"
#include "base/memory/ref_counted_memory.h"
#include "base/test/run_until.h"
#include "base/test/scoped_feature_list.h"
#include "build/build_config.h"
#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/startup/doors_document.h"
#include "chrome/browser/ui/browser_init_state.h"
#endif
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/side_panel/side_panel_entry.h"
#include "chrome/browser/ui/side_panel/side_panel_ui.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/location_bar/doors_host.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/ui_test_utils.h"
#include "content/public/browser/url_data_source.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/view_tracker.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

namespace {

class LoomPeekTestDocument : public content::URLDataSource {
 public:
  std::string GetSource() override {
    return std::string(chrome::kPackagedMagicanUiOrigin) + "/";
  }

  void StartDataRequest(const GURL&,
                        const content::WebContents::Getter&,
                        GotDataCallback reply) override {
    std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
        "<!doctype html><meta charset=utf-8><title>Loom</title>"));
  }

  std::string GetMimeType(const GURL&) override { return "text/html"; }
  bool ShouldServeMimeTypeAsContentTypeHeader() override { return true; }
};

class DoorsHostBrowserTest : public InProcessBrowserTest {
 public:
  DoorsHostBrowserTest() {
    feature_list_.InitWithFeatures({chrome::features::kMagicanLeftLoom},
                                   {chrome::features::kMagicanComposerBar});
  }

 protected:
  BrowserView& browser_view() {
    return *BrowserView::GetBrowserViewForBrowser(browser());
  }

  void SetUpNarrowLoom() {
    browser_view().GetWidget()->SetBounds(gfx::Rect(10, 10, 850, 850));
    RunScheduledLayouts();
    ASSERT_TRUE(browser_view().CanShowLoomPeekPopup());
  }

  void ShowPanel() {
    SidePanelUI* panel = SidePanelUI::From(browser());
    ASSERT_TRUE(panel);
    panel->Show(SidePanelEntryId::kBookmarks);
    ASSERT_TRUE(base::test::RunUntil([&] {
      return panel->GetCurrentEntryId() == SidePanelEntryId::kBookmarks;
    }));
  }

 private:
  base::test::ScopedFeatureList feature_list_;
};

// A narrow fallback leaves the browser page and open tools panel in place.
IN_PROC_BROWSER_TEST_F(DoorsHostBrowserTest, LoomPeekLeavesThePageInPlace) {
  content::URLDataSource::Add(browser()->GetProfile(),
                              std::make_unique<LoomPeekTestDocument>());
  ASSERT_TRUE(embedded_test_server()->Start());
  const GURL page = embedded_test_server()->GetURL("/title1.html");
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), page));
  ASSERT_NO_FATAL_FAILURE(ShowPanel());
  ASSERT_NO_FATAL_FAILURE(SetUpNarrowLoom());

  BrowserView& view = browser_view();
  views::FocusManager* focus = view.GetFocusManager();
  ASSERT_TRUE(focus);
  views::View* focused = focus->GetFocusedView();
  views::ViewTracker tracker(focused);

  EXPECT_TRUE(focus->ProcessAccelerator(magican::DoorsHost::LoomShortcut()));
  magican::DoorsHost* host = magican::DoorsHost::GetForTesting(browser());
  ASSERT_TRUE(host);
  EXPECT_EQ(host->document_url_for_testing().path(), "/loom");
  EXPECT_EQ(host->document_url_for_testing().query(), "standalone=1");
  EXPECT_TRUE(host->document_url_for_testing().ref().empty());
  content::WebContents* doors = host->web_contents_for_testing();
  ASSERT_TRUE(doors);
  ASSERT_TRUE(content::WaitForLoadStop(doors));
  EXPECT_EQ(magican::DoorsHost::kFrameName,
            content::EvalJs(doors, "window.name"));
  EXPECT_TRUE(chrome::IsPackagedMagicanUiUrl(doors->GetLastCommittedURL()));
  EXPECT_EQ(doors->GetLastCommittedURL(), host->document_url_for_testing());
  EXPECT_EQ(SidePanelUI::From(browser())->GetCurrentEntryId(),
            SidePanelEntryId::kBookmarks);
  EXPECT_EQ(browser()->GetTabStripModel()->GetActiveWebContents()->GetLastCommittedURL(),
            page);

  host->CloseForTesting();
  EXPECT_EQ(magican::DoorsHost::GetForTesting(browser()), nullptr);
  EXPECT_TRUE(view.GetWidget()->IsActive());
  if (focused) {
    EXPECT_EQ(focus->GetFocusedView(), tracker.view());
  }
  EXPECT_EQ(SidePanelUI::From(browser())->GetCurrentEntryId(),
            SidePanelEntryId::kBookmarks);
}

IN_PROC_BROWSER_TEST_F(DoorsHostBrowserTest, WideShortcutSkipsThePopup) {
  browser_view().GetWidget()->SetBounds(gfx::Rect(10, 10, 1650, 850));
  RunScheduledLayouts();
  ASSERT_FALSE(browser_view().CanShowLoomPeekPopup());
  const int tabs_before = browser()->GetTabStripModel()->count();
  EXPECT_TRUE(browser_view().GetFocusManager()->ProcessAccelerator(
      magican::DoorsHost::LoomShortcut()));
  EXPECT_FALSE(magican::DoorsHost::GetForTesting(browser()));
  EXPECT_EQ(browser()->GetTabStripModel()->count(), tabs_before);
}

#if BUILDFLAG(IS_MAC)
IN_PROC_BROWSER_TEST_F(DoorsHostBrowserTest, LoomPeekUsesTheNativeOwner) {
  content::URLDataSource::Add(browser()->GetProfile(),
                              std::make_unique<LoomPeekTestDocument>());
  ASSERT_NO_FATAL_FAILURE(SetUpNarrowLoom());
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
      tab,
      GURL(chrome::kPackagedMagicanUiOrigin).Resolve("/loom?standalone=1")));
  ASSERT_TRUE(content::ExecJs(tab, "window.name = 'magican-doors';"));
  EXPECT_EQ(nullptr, magican::startup::DoorsOwnerForDocument(
                         *tab->GetPrimaryMainFrame()));

  magican::DoorsHost::ShowLoomPeek(browser());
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

  magican::DoorsHost::ShowLoomPeek(browser());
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
