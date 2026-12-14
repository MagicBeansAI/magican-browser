// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>
#include <string>

#include "base/check.h"
#include "base/memory/weak_ptr.h"
#include "base/run_loop.h"
#include "base/test/run_until.h"
#include "base/test/scoped_feature_list.h"
#include "base/test/simple_test_tick_clock.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/tab_list/tab_list_interface.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/global_routing_id.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/site_instance.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/gfx/geometry/rect.h"
#include "url/gurl.h"

namespace magican::automation {

class LatePopupBrowserTest : public InProcessBrowserTest {
 public:
  LatePopupBrowserTest() {
    // Both are on by default in v1; pin them so the kill switches can't
    // silently turn this fixture into a no-op.
    feature_.InitWithFeatures({chrome::features::kMagicanPhase3,
                               chrome::features::kMagicanNativeAutomation},
                              {});
  }

 protected:
  void SetUpOnMainThread() override {
    // This fixture drives its own host. Browser tests run with --test-type,
    // so the startup service stays off (automation_service.cc).
    host_ = std::make_unique<BrowserAutomationHost>();
    clock_.SetNowTicks(base::TimeTicks() + base::Seconds(1));
    host_->popup_clock_ = &clock_;
  }

  void TearDownOnMainThread() override { host_.reset(); }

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

  void AdvanceClock(base::TimeDelta delta) { clock_.Advance(delta); }

  void RetryHandoffBeforeEndRun(tabs::TabInterface& opener) {
    auto disposition = host_->registry().CloseLane(kLane, /*keep_tabs=*/true);
    EXPECT_TRUE(disposition.to_close.empty());
    host_->NoteLaneEnd(kLane, /*keep_tabs=*/true, disposition.to_close);
    ASSERT_TRUE(host_->registry().RunIsOpen(kLane));
    // Model a second control close during teardown, before EndRun can hide
    // a missing first-call guard.
    host_->NoteLaneEnd(kLane, /*keep_tabs=*/false,
                       {opener.GetHandle().raw_value()});
    host_->registry().EndRun(kLane, /*keep_tabs=*/true);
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
  base::SimpleTestTickClock clock_;
  base::test::ScopedFeatureList feature_;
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
  ASSERT_NO_FATAL_FAILURE(RetryHandoffBeforeEndRun(*opener));
  const auto retried = OpenFrom(*opener);
  base::RunLoop().RunUntilIdle();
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

#if BUILDFLAG(IS_MAC)
IN_PROC_BROWSER_TEST_F(LatePopupBrowserTest,
                       LaneGroupKeepsAnAddedPackagedTabInItsWorkspace) {
  auto* opener = OpenTab();
  auto* work = OpenTab();
  ASSERT_TRUE(opener && work);
  ASSERT_NO_FATAL_FAILURE(OwnOpener(*opener));
  SetUpGroupedSurface(*opener, /*in_owner_window=*/true);
  auto* window = opener->GetBrowserWindowInterface();
  auto* strip = window->GetTabStripModel();
  const auto group = opener->GetGroup();
  ASSERT_TRUE(group);
  strip->AddToExistingGroup({strip->GetIndexOfTab(work)}, *group);
  ASSERT_TRUE(content::NavigateToURL(
      work->GetContents(),
      GURL(chrome::kPackagedMagicanUiOrigin).Resolve("/work")));
  ASSERT_TRUE(chrome::IsPackagedMagicanUiUrl(
      work->GetContents()->GetLastCommittedURL()));

  auto* init = BrowserInitState::From(window);
  ASSERT_TRUE(init);
  ASSERT_TRUE(
      init->RestoreImportedMagicanWorkspace({.principal = "owner",
                                             .workspace_id = "review",
                                             .sign_in_set_id = "personal",
                                             .generation = "current"}));

  MoveLaneToOwnWindow();
  EXPECT_EQ(window, opener->GetBrowserWindowInterface());
  EXPECT_EQ(window, work->GetBrowserWindowInterface());
  EXPECT_EQ(group, opener->GetGroup());
  EXPECT_EQ(group, work->GetGroup());
}
#endif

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

IN_PROC_BROWSER_TEST_F(LatePopupBrowserTest,
                       LatePopupsStopClosingAtTheOriginalDeadline) {
  auto* opener = OpenTab();
  ASSERT_TRUE(opener);
  ASSERT_NO_FATAL_FAILURE(OwnOpener(*opener));
  EndRun(/*keep_tabs=*/false);
  AdvanceClock(base::Seconds(59));
  const auto before = OpenFrom(*opener);
  ASSERT_TRUE(base::test::RunUntil([&] { return !before; }));

  const auto queued_before = OpenFrom(*opener);
  AdvanceClock(base::Seconds(1));
  const auto at_deadline = OpenFrom(*opener);
  base::RunLoop().RunUntilIdle();
  EXPECT_TRUE(queued_before);
  EXPECT_TRUE(at_deadline);
}

IN_PROC_BROWSER_TEST_F(LatePopupBrowserTest,
                       NewRendererLinkTargetIsClaimedAfterNativeInsertion) {
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* opener = OpenTab();
  ASSERT_TRUE(opener);
  auto* source = opener->GetContents();
  ASSERT_TRUE(content::NavigateToURL(
      source, embedded_test_server()->GetURL("/title1.html")));
  ASSERT_NO_FATAL_FAILURE(OwnOpener(*opener));

  // Simulate a renderer's link request through the real WebContents delegate,
  // not a manufactured new-tab receipt. This route returns the inserted tab,
  // unlike the pending WebContents supplied by window.open.
  auto* frame = source->GetPrimaryMainFrame();
  const auto frame_id = frame->GetGlobalId();
  content::OpenURLParams params(
      embedded_test_server()->GetURL("/title2.html"), content::Referrer(),
      WindowOpenDisposition::kNewBackgroundTab, ui::PAGE_TRANSITION_LINK,
      /*is_renderer_initiated=*/true);
  params.source_render_process_id = frame_id.child_id.GetUnsafeValue();
  params.source_render_frame_id = frame_id.frame_routing_id;
  params.initiator_origin = frame->GetLastCommittedOrigin();
  params.source_site_instance = frame->GetSiteInstance();
  params.user_gesture = true;
  auto* popup = source->OpenURL(params, {});
  ASSERT_TRUE(popup);
  ASSERT_NE(source, popup);
  auto* tab = tabs::TabInterface::MaybeGetFromContents(popup);
  ASSERT_TRUE(tab);
  EXPECT_TRUE(host_->registry().IsOwned(kLane, tab->GetHandle().raw_value()));
}

IN_PROC_BROWSER_TEST_F(LatePopupBrowserTest, RevokeSweepKeepsUserTouchedTab) {
  auto* opener = OpenTab();
  ASSERT_TRUE(opener);
  ASSERT_NO_FATAL_FAILURE(OwnOpener(*opener));
  auto contents = opener->GetContents()->GetWeakPtr();
  const TabKey key = opener->GetHandle().raw_value();
  host_->registry().EndRun(kLane, /*keep_tabs=*/false);

  Veto(contents.get());
  // True means the session may hand the tab back to the user.
  EXPECT_TRUE(host_->CloseTabUnlessUserKeepsIt(key));
  base::RunLoop().RunUntilIdle();
  EXPECT_TRUE(contents);
}

}  // namespace magican::automation
