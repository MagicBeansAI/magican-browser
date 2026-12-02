// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>
#include <string>

#include "base/check.h"
#include "base/memory/weak_ptr.h"
#include "base/run_loop.h"
#include "base/test/run_until.h"
#include "base/test/scoped_command_line.h"
#include "base/test/scoped_feature_list.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/tab_list/tab_list_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_features.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "ui/base/page_transition_types.h"
#include "ui/gfx/geometry/rect.h"
#include "url/gurl.h"

namespace magican::automation {

class LatePopupBrowserTest : public InProcessBrowserTest {
 public:
  LatePopupBrowserTest() {
    feature_.InitAndEnableFeature(chrome::features::kMagicanPhase3);
  }

 protected:
  void SetUpOnMainThread() override {
    // Start only this fixture's host. Browser startup used its ordinary flags.
    command_line_ = std::make_unique<base::test::ScopedCommandLine>();
    command_line_->GetProcessCommandLine()->AppendSwitch(
        switches::kMagicanNativeAutomation);
    host_ = std::make_unique<BrowserAutomationHost>();
  }

  void TearDownOnMainThread() override {
    host_.reset();
    command_line_.reset();
  }

  tabs::TabInterface* OpenTab() {
    auto* tabs = GetTabListInterface();
    return tabs->OpenTab(GURL("about:blank"), tabs->GetTabCount(),
                         /*foreground=*/false);
  }

  void OwnOpener(tabs::TabInterface& tab) {
    host_->registry().GrantLane(kLane);
    const auto key = tab.GetHandle().raw_value();
    ASSERT_TRUE(host_->registry().Own(kLane, key));
    host_->Watch(key, tab.GetContents());
  }

  void EndRun(bool keep_tabs) {
    auto disposition = host_->registry().CloseLane(kLane, keep_tabs);
    // Hold the opener alive to model a close that is still unloading.
    host_->NoteLaneEnd(kLane, keep_tabs, disposition.to_close);
    for (TabKey key : disposition.to_close) {
      host_->registry().DropTab(key);
    }
    host_->registry().EndRun(kLane, keep_tabs);
  }

  void SetUpGroupedSurface(tabs::TabInterface& opener, bool in_owner_window) {
    auto* window = opener.GetBrowserWindowInterface();
    auto* strip = window->GetTabStripModel();
    const int index = strip->GetIndexOfTab(&opener);
    const auto group = strip->AddToNewGroup({index});
    strip->ActivateTabAt(strip->GetIndexOfTab(&opener));
    host_->surfaces_[kLane] = {window->GetSessionID(), group, in_owner_window};
  }

  void MoveLaneToOwnWindow() { host_->MoveLaneToOwnWindow(kLane); }

  void ReportPopup(tabs::TabInterface& opener, content::WebContents& target) {
    host_->OnPopupOpened(opener.GetHandle().raw_value(),
                         opener.GetContents()->GetPrimaryMainFrame(), &target);
  }

  base::WeakPtr<content::WebContents> OpenFrom(tabs::TabInterface& opener) {
    auto* window = opener.GetBrowserWindowInterface();
    auto popup = content::WebContents::Create(
        content::WebContents::CreateParams(window->GetProfile()));
    auto contents = popup->GetWeakPtr();
    ReportPopup(opener, *popup);
    window->GetTabStripModel()->AddWebContents(
        std::move(popup), TabStripModel::kNoTab, ui::PAGE_TRANSITION_LINK,
        AddTabTypes::ADD_NONE);
    return contents;
  }

  void Veto(content::WebContents* popup) { host_->VetoPopupCleanup(popup); }

  static constexpr char kLane[] = "late-popup-run";
  std::unique_ptr<BrowserAutomationHost> host_;

 private:
  base::test::ScopedFeatureList feature_;
  std::unique_ptr<base::test::ScopedCommandLine> command_line_;
};

IN_PROC_BROWSER_TEST_F(LatePopupBrowserTest, ClosesOnlyTheAttributedPopup) {
  auto* opener = OpenTab();
  auto* unrelated = OpenTab();
  ASSERT_TRUE(opener && unrelated);
  ASSERT_NO_FATAL_FAILURE(OwnOpener(*opener));
  EndRun(/*keep_tabs=*/false);

  const auto unrelated_popup = OpenFrom(*unrelated);
  const auto late = OpenFrom(*opener);
  ASSERT_TRUE(base::test::RunUntil([&] { return !late; }));
  EXPECT_TRUE(unrelated_popup);
}

IN_PROC_BROWSER_TEST_F(LatePopupBrowserTest,
                       UserVetoAndRegrantCancelPostedClose) {
  auto* opener = OpenTab();
  auto* other_opener = OpenTab();
  ASSERT_TRUE(opener && other_opener);
  ASSERT_NO_FATAL_FAILURE(OwnOpener(*opener));
  ASSERT_NO_FATAL_FAILURE(OwnOpener(*other_opener));
  EndRun(/*keep_tabs=*/false);

  const auto touched = OpenFrom(*opener);
  ASSERT_TRUE(touched);
  Veto(touched.get());
  base::RunLoop().RunUntilIdle();
  EXPECT_TRUE(touched);

  const auto stale = OpenFrom(*other_opener);
  ASSERT_TRUE(stale);
  host_->registry().GrantLane(kLane);
  base::RunLoop().RunUntilIdle();
  EXPECT_TRUE(stale);
}

IN_PROC_BROWSER_TEST_F(LatePopupBrowserTest, FirstHandoffIsFinalOnRetry) {
  auto* opener = OpenTab();
  ASSERT_TRUE(opener);
  ASSERT_NO_FATAL_FAILURE(OwnOpener(*opener));
  EndRun(/*keep_tabs=*/true);
  const auto handed_off = OpenFrom(*opener);

  // A later control retry cannot turn the original handoff into cleanup.
  const TabKey opener_key = opener->GetHandle().raw_value();
  host_->NoteLaneEnd(kLane, /*keep_tabs=*/false, {opener_key});
  const auto retried = OpenFrom(*opener);
  base::RunLoop().RunUntilIdle();
  EXPECT_TRUE(handed_off);
  EXPECT_TRUE(retried);
}

IN_PROC_BROWSER_TEST_F(LatePopupBrowserTest,
                       LaneAutoGroupingAndHostMoveDoNotVetoCleanup) {
  auto* opener = OpenTab();
  ASSERT_TRUE(opener);
  ASSERT_NO_FATAL_FAILURE(OwnOpener(*opener));
  SetUpGroupedSurface(*opener, /*in_owner_window=*/true);
  auto* old_window = opener->GetBrowserWindowInterface();
  MoveLaneToOwnWindow();
  ASSERT_NE(old_window, opener->GetBrowserWindowInterface());
  ASSERT_TRUE(opener->GetGroup());

  auto* strip = opener->GetBrowserWindowInterface()->GetTabStripModel();
  strip->ActivateTabAt(strip->GetIndexOfTab(opener));
  EndRun(/*keep_tabs=*/false);
  const auto late = OpenFrom(*opener);
  ASSERT_TRUE(late);
  auto* late_tab = tabs::TabInterface::MaybeGetFromContents(late.get());
  ASSERT_TRUE(late_tab);
  EXPECT_EQ(opener->GetGroup(), late_tab->GetGroup());
  EXPECT_TRUE(base::test::RunUntil([&] { return !late; }));
}

IN_PROC_BROWSER_TEST_F(LatePopupBrowserTest,
                       ReusedAppTabIsNeverClaimedOrClosedAsAPopup) {
  auto* opener = OpenTab();
  ASSERT_TRUE(opener);
  ASSERT_NO_FATAL_FAILURE(OwnOpener(*opener));
  auto* window = CreateBrowserWindow(BrowserWindowCreateParams::CreateForApp(
      "existing-app", /*trusted_source=*/false, gfx::Rect(),
      opener->GetBrowserWindowInterface()->GetProfile(),
      /*user_gesture=*/true));
  ASSERT_TRUE(window);
  AddBlankTabAndShow(window);
  auto* app_tab = window->GetTabStripModel()->GetActiveTab();
  ASSERT_TRUE(app_tab);
  auto contents = app_tab->GetContents()->GetWeakPtr();

  // Navigate's existing-target branch supplies false to this delegate hook.
  chrome::RecordRendererOpenedTab(opener->GetContents(), *contents,
                                  /*created_new_contents=*/false);
  ReportPopup(*opener, *contents);
  EXPECT_FALSE(host_->registry().LaneOf(app_tab->GetHandle().raw_value()));

  EndRun(/*keep_tabs=*/false);
  ReportPopup(*opener, *contents);
  base::RunLoop().RunUntilIdle();
  EXPECT_TRUE(contents);
}

}  // namespace magican::automation
