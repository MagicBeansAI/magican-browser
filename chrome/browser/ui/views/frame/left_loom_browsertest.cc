// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/ref_counted.h"
#include "base/memory/ref_counted_memory.h"
#include "base/run_loop.h"
#include "base/test/run_until.h"
#include "base/test/scoped_feature_list.h"
#include "build/build_config.h"
#if BUILDFLAG(IS_MAC)
#include "base/mac/mac_util.h"
#include "chrome/browser/magican/startup/startup_custody.h"
#include "chrome/browser/magican/startup/startup_document.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/ui/views/frame/glass_frame_service.h"
#include "chrome/test/base/interactive_test_utils.h"
#endif
#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_element_identifiers.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/side_panel/side_panel_entry.h"
#include "chrome/browser/ui/side_panel/side_panel_entry_id.h"
#include "chrome/browser/ui/side_panel/side_panel_registry.h"
#include "chrome/browser/ui/side_panel/side_panel_ui.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state_controller.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/custom_corners_background.h"
#include "chrome/browser/ui/views/frame/left_loom_coordinator.h"
#include "chrome/browser/ui/views/frame/left_loom_web_view.h"
#include "chrome/browser/ui/views/frame/multi_contents_view.h"
#include "chrome/browser/ui/views/frame/shadow_frame_view.h"
#include "chrome/browser/ui/views/frame/vertical_tab_strip_region_view.h"
#include "chrome/browser/ui/views/location_bar/doors_host.h"
#include "chrome/browser/ui/views/location_bar/location_bar_view.h"
#include "chrome/browser/ui/views/side_panel/magican/magican_side_panel_coordinator.h"
#include "chrome/browser/ui/views/side_panel/side_panel.h"
#include "chrome/browser/ui/views/toolbar/toolbar_view.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/common/pref_names.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/omnibox/browser/location_bar_model.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/url_data_source.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "content/public/test/test_navigation_observer.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/ui_base_features.h"
#include "ui/events/base_event_utils.h"
#include "ui/events/event.h"
#include "ui/events/event_constants.h"
#include "ui/gfx/animation/animation_test_api.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/scoped_animation_duration_scale_mode.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/native/native_view_host.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/interaction/element_tracker_views.h"
#include "ui/views/test/button_test_api.h"
#include "ui/views/view.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

namespace magican {
namespace {

class DockContractDocument : public content::URLDataSource {
 public:
  std::string GetSource() override {
    return std::string(chrome::kPackagedMagicanUiOrigin) + "/";
  }

  void StartDataRequest(const GURL&,
                        const content::WebContents::Getter&,
                        GotDataCallback reply) override {
    std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
        "<!doctype html><meta charset=utf-8><title>Loom contract</title>"));
  }

  std::string GetMimeType(const GURL&) override { return "text/html"; }
  bool ShouldServeMimeTypeAsContentTypeHeader() override { return true; }
};

class ComposerBarBrowserTest : public InProcessBrowserTest {
 public:
  ComposerBarBrowserTest() {
    features_.InitWithFeatures({chrome::features::kMagicanComposerBar,
                                chrome::features::kMagicanVibeDevModePolicy},
                               {});
  }

 private:
  base::test::ScopedFeatureList features_;
};

constexpr char kConnectComposer[] = R"JS(
  (async () => {
    const deadline = performance.now() + 5000;
    while (!window.magican?.composer && performance.now() < deadline) {
      await new Promise(resolve => setTimeout(resolve, 20));
    }
    if (!window.magican?.composer) return false;
    window.magican.composer.connect((kind, data) => {
      if (kind === 'focusRequest') document.body.dataset.focusReason = data;
    });
    return true;
  })()
)JS";

IN_PROC_BROWSER_TEST_F(ComposerBarBrowserTest,
                       FloorLinkLandingIsOneUseAndRejectsHistoryEdits) {
  content::URLDataSource::Add(browser()->GetProfile(),
                              std::make_unique<DockContractDocument>());
  auto* tab = browser()->tab_strip_model()->GetActiveWebContents();
  const GURL origin(chrome::kPackagedMagicanUiOrigin);
  const GURL original = origin.Resolve("/chat?q=original");
  ASSERT_TRUE(content::NavigateToURL(tab, original));
  EXPECT_EQ(original,
            startup::TakeFloorLinkLanding(*tab->GetPrimaryMainFrame()));
  EXPECT_FALSE(startup::TakeFloorLinkLanding(*tab->GetPrimaryMainFrame()));

  const GURL pending = origin.Resolve("/chat?q=pending");
  ASSERT_TRUE(content::NavigateToURL(tab, pending));
  ASSERT_TRUE(
      content::ExecJs(tab, "history.replaceState(null, '', '?q=edited');"));
  ASSERT_TRUE(
      content::ExecJs(tab, "history.replaceState(null, '', '?q=pending');"));
  EXPECT_FALSE(startup::TakeFloorLinkLanding(*tab->GetPrimaryMainFrame()));

  ASSERT_TRUE(content::NavigateToURL(tab, origin.Resolve("/chat")));
  ASSERT_TRUE(
      content::ExecJs(tab, "history.pushState(null, '', '?q=fabricated');"));
  EXPECT_FALSE(startup::TakeFloorLinkLanding(*tab->GetPrimaryMainFrame()));
}

IN_PROC_BROWSER_TEST_F(ComposerBarBrowserTest, DockWaitsForTheOwnedDocument) {
  content::URLDataSource::Add(browser()->GetProfile(),
                              std::make_unique<DockContractDocument>());
  auto* view = BrowserView::GetBrowserViewForBrowser(browser());
  auto* bar = view->composer_bar_for_testing();
  ASSERT_TRUE(bar);
  ASSERT_FALSE(bar->GetVisible());
  ASSERT_TRUE(view->IsLocationBarVisible());

  const GURL url("chrome-untrusted://magican-app/composer");
  auto* page = view->GetActiveWebContents();
  ASSERT_TRUE(content::NavigateToURL(page, url));
  EXPECT_EQ(false, content::EvalJs(page, "!!window.magican?.composer"));
  EXPECT_FALSE(bar->GetVisible());

  auto* contents = bar->web_contents();
  ASSERT_TRUE(contents);
  ASSERT_TRUE(content::NavigateToURL(contents, url));
  ASSERT_EQ(true, content::EvalJs(contents, kConnectComposer));
  ASSERT_TRUE(base::test::RunUntil([&] { return bar->GetVisible(); }));
  RunScheduledLayouts();
  EXPECT_GE(bar->GetBoundsInScreen().y(),
            view->GetContentsView()->GetBoundsInScreen().bottom());

  view->SetFocusToLocationBar(/*is_user_initiated=*/true);
  EXPECT_EQ("address", content::EvalJs(contents, R"JS(
    (async () => {
      const deadline = performance.now() + 5000;
      while (!document.body.dataset.focusReason && performance.now() < deadline) {
        await new Promise(resolve => setTimeout(resolve, 20));
      }
      return document.body.dataset.focusReason;
    })()
  )JS"));

#if BUILDFLAG(IS_MAC)
  constexpr int kCommandModifier = ui::EF_COMMAND_DOWN;
#else
  constexpr int kCommandModifier = ui::EF_CONTROL_DOWN;
#endif
  ASSERT_TRUE(view->GetFocusManager()->ProcessAccelerator(
      ui::Accelerator(ui::VKEY_K, kCommandModifier)));
  EXPECT_EQ("command", content::EvalJs(contents, R"JS(
    (async () => {
      const deadline = performance.now() + 5000;
      while (document.body.dataset.focusReason !== 'command' &&
             performance.now() < deadline) {
        await new Promise(resolve => setTimeout(resolve, 20));
      }
      return document.body.dataset.focusReason;
    })()
  )JS"));

  browser()->GetProfile()->GetPrefs()->SetBoolean(prefs::kMagicanComposerAtTop,
                                                 true);
  RunScheduledLayouts();
  EXPECT_LE(bar->GetBoundsInScreen().bottom(),
            view->GetContentsView()->GetBoundsInScreen().y());

  content::TestNavigationObserver recovery(contents);
  content::CrashTab(contents);
  EXPECT_FALSE(bar->GetVisible());
  EXPECT_TRUE(view->IsLocationBarVisible());
  recovery.Wait();
  ASSERT_TRUE(recovery.last_navigation_succeeded());
  EXPECT_EQ(url, contents->GetLastCommittedURL());
  EXPECT_FALSE(bar->GetVisible());
  ASSERT_EQ(true, content::EvalJs(contents, kConnectComposer));
  EXPECT_TRUE(base::test::RunUntil([&] { return bar->GetVisible(); }));
}

IN_PROC_BROWSER_TEST_F(ComposerBarBrowserTest,
                       DevModeFollowsTheActiveDocument) {
  content::URLDataSource::Add(browser()->GetProfile(),
                              std::make_unique<DockContractDocument>());
  auto* view = BrowserView::GetBrowserViewForBrowser(browser());
  auto* page = view->GetActiveWebContents();
  ASSERT_TRUE(content::NavigateToURL(page, GURL("about:blank")));

  auto* bar = view->composer_bar_for_testing();
  ASSERT_TRUE(bar);
  auto* dock = bar->web_contents();
  ASSERT_TRUE(dock);
  ASSERT_TRUE(content::NavigateToURL(
      dock, GURL("chrome-untrusted://magican-app/composer")));
  ASSERT_EQ(true, content::EvalJs(dock, kConnectComposer));

  constexpr char kReadPolicy[] = R"JS(
    window.magican.composer.getState().then(({modePolicy: policy}) =>
      [policy.allowedModes.join(','), policy.defaultMode,
       policy.currentMode, policy.studio].join('|'))
  )JS";
  EXPECT_EQ("go,do,teach,dev|go|go|false", content::EvalJs(dock, kReadPolicy));
  EXPECT_EQ("go,dev", content::EvalJs(dock, R"JS(
    (async () => {
      const composer = window.magican.composer;
      const state = await composer.getState();
      composer.setMode('dev', 'still', 'stale');
      const refused = (await composer.getState()).modePolicy.currentMode;
      composer.setMode('dev', 'still', state.tabRevision);
      const accepted = (await composer.getState()).modePolicy.currentMode;
      return [refused, accepted].join(',');
    })()
  )JS"));

  ASSERT_TRUE(content::NavigateToURL(
      page, GURL("chrome-untrusted://magican-app/vibe")));
  EXPECT_EQ("go,dev|dev|dev|true", content::EvalJs(dock, kReadPolicy));

  ASSERT_TRUE(content::NavigateToURL(page, GURL("about:blank")));
  EXPECT_EQ("go,do,teach,dev|go|go|false", content::EvalJs(dock, kReadPolicy));
}

class RetiredHostLayoutBrowserTest : public InProcessBrowserTest {
 public:
  RetiredHostLayoutBrowserTest() {
    features_.InitWithFeatures(
        {
            chrome::features::kMagicanComposerBar,
            chrome::features::kMagicanLeftLoom,
        },
        {});
  }

 private:
  base::test::ScopedFeatureList features_;
};

IN_PROC_BROWSER_TEST_F(RetiredHostLayoutBrowserTest,
                       RetiredHostRestoresLoomAndComposerPageAxis) {
  gfx::ScopedAnimationDurationScaleMode disable(
      gfx::ScopedAnimationDurationScaleMode::ZERO_DURATION);
  auto* profile = browser()->GetProfile();
  auto* prefs = profile->GetPrefs();
  prefs->SetBoolean(prefs::kVerticalTabsEnabled, false);
  prefs->SetBoolean(prefs::kSidePanelHorizontalAlignment, true);
  content::URLDataSource::Add(profile,
                              std::make_unique<DockContractDocument>());
  auto* view = BrowserView::GetBrowserViewForBrowser(browser());
  ASSERT_TRUE(view);
  view->GetWidget()->SetBounds(gfx::Rect(10, 10, 1440, 850));

  auto* composer = view->composer_bar_for_testing();
  ASSERT_TRUE(composer);
  ASSERT_TRUE(composer->web_contents());
  const GURL origin(chrome::kPackagedMagicanUiOrigin);
  ASSERT_TRUE(content::NavigateToURL(composer->web_contents(),
                                     origin.Resolve("/composer")));
  ASSERT_EQ(true, content::EvalJs(composer->web_contents(), kConnectComposer));
  ASSERT_TRUE(content::NavigateToURL(view->GetActiveWebContents(),
                                     origin.Resolve("/home")));

  auto* loom = view->left_loom_rail_for_testing();
  ASSERT_TRUE(loom);
  ASSERT_TRUE(loom->web_contents());
  ASSERT_TRUE(content::NavigateToURL(loom->web_contents(),
                                     origin.Resolve("/loom?left-loom=1")));
  ASSERT_TRUE(content::ExecJs(loom->web_contents(),
                              "location.replace('#ready/still/work');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return composer->GetVisible() && view->IsLeftLoomRailReserved() &&
           loom->width() >= LeftLoomCoordinator::kMinOpenWidth;
  }));

  auto* registry = SidePanelRegistry::From(browser()->GetActiveTabInterface());
  ASSERT_TRUE(registry);
  constexpr int kPanelWidth = 360;
  // Register stand-ins so the test can exercise a retired selection without
  // relaunching the production host. Both entries have the same saved width.
  {
    ScopedDictPrefUpdate widths(prefs, prefs::kSidePanelIdToWidth);
    for (auto id : {SidePanelEntryId::kBookmarks, SidePanelEntryId::kMagican}) {
      const SidePanelEntry::Key key(id);
      if (registry->GetEntryForKey(key)) {
        ASSERT_TRUE(registry->Deregister(key));
      }
      auto entry = std::make_unique<SidePanelEntry>(
          SidePanelType::kToolbar, key,
          base::BindRepeating([](SidePanelEntryScope&) {
            return std::make_unique<views::View>();
          }),
          base::NullCallback());
      entry->set_should_show_header(false);
      ASSERT_TRUE(registry->Register(std::move(entry)));
      widths->Set(SidePanelEntryIdToString(id), kPanelWidth);
    }
  }
  {
    ScopedDictPrefUpdate alignment(prefs, prefs::kSidePanelAlignmentOverrides);
    alignment->Set(SidePanelEntryIdToString(SidePanelEntryId::kMagican), false);
  }

  auto* panel = SidePanelUI::From(browser());
  auto* panel_view = view->side_panel();
  ASSERT_TRUE(panel);
  ASSERT_TRUE(panel_view);
  ASSERT_TRUE(MagicanSidePanelCoordinator::UsesFloorChat());
  RunScheduledLayouts();

  const auto page_bounds = [&] {
    return view->GetContentsView()->GetBoundsInScreen();
  };
  const auto composer_axis = [&] {
    return composer->GetBoundsInScreen().CenterPoint().x();
  };
  const gfx::Rect full_page = page_bounds();
  const gfx::Size full_minimum = view->GetWidget()->GetMinimumSize();
  const int full_loom_width = loom->width();
  EXPECT_EQ(full_page.CenterPoint().x(), composer_axis());

  panel->Show(SidePanelEntryId::kBookmarks);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return panel->GetCurrentEntryId() == SidePanelEntryId::kBookmarks &&
           !panel_view->bounds().IsEmpty();
  }));
  RunScheduledLayouts();
  const gfx::Rect booked_page = page_bounds();
  ASSERT_LT(booked_page.width(), full_page.width());
  EXPECT_EQ(booked_page.CenterPoint().x(), composer_axis());

  panel->Show(SidePanelEntryId::kMagican);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return panel->GetCurrentEntryId() == SidePanelEntryId::kMagican &&
           panel_view->bounds().IsEmpty();
  }));
  RunScheduledLayouts();
  EXPECT_TRUE(panel_view->GetVisible());
  EXPECT_TRUE(panel_view->DropsRetiredMagicanHostColumn());
  EXPECT_FALSE(panel_view->IsRightAligned());
  EXPECT_EQ(kPanelWidth, panel_view->GetPreferredSize().width());
  EXPECT_EQ(full_loom_width, loom->width());
  EXPECT_EQ(full_page, page_bounds());
  EXPECT_EQ(full_page.CenterPoint().x(), composer_axis());
  EXPECT_EQ(full_minimum, view->GetWidget()->GetMinimumSize());

  panel->Show(SidePanelEntryId::kBookmarks);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return panel->GetCurrentEntryId() == SidePanelEntryId::kBookmarks &&
           !panel_view->bounds().IsEmpty();
  }));
  RunScheduledLayouts();
  EXPECT_EQ(booked_page, page_bounds());
  EXPECT_EQ(booked_page.CenterPoint().x(), composer_axis());
}

class LeftLoomBrowserTest : public InProcessBrowserTest {
 public:
  LeftLoomBrowserTest() {
    feature_list_.InitWithFeatures({chrome::features::kMagicanLeftLoom,
                                    chrome::features::kMagicanNativeAutomation,
                                    chrome::features::kMagicanPhase3},
                                   {});
  }

 protected:
  BrowserView* browser_view() {
    return BrowserView::GetBrowserViewForBrowser(browser());
  }

  views::WebView* loom() {
    return browser_view()->left_loom_rail_for_testing();
  }

  void SetUpFoldedLoom() {
    ASSERT_TRUE(loom());
    auto* contents = loom()->web_contents();
    ASSERT_TRUE(contents);
    ASSERT_TRUE(content::WaitForLoadStop(contents));
    // Exercise the native presentation contract without a live engine.
    ASSERT_TRUE(content::ExecJs(contents, "location.replace('#ready/still');"));
    ASSERT_TRUE(base::test::RunUntil([&] { return loom()->GetVisible(); }));
    ASSERT_TRUE(content::ExecJs(contents, "location.replace('#fold/still');"));
    ASSERT_TRUE(base::test::RunUntil(
        [&] { return loom()->width() == LeftLoomCoordinator::kFoldedWidth; }));
  }

  void CheckDockToggleFromPeek(bool packaged);

  void WaitForShippedChevronWidth(bool expanded) {
    ASSERT_EQ(true, content::EvalJs(loom()->web_contents(), content::JsReplace(
        R"JS(
          (async () => {
            const deadline = performance.now() + 5000;
            while (document.getElementById('loom-dock-toggle')
                ?.getAttribute('aria-expanded') !== $1) {
              if (performance.now() > deadline) return false;
              await new Promise(resolve => setTimeout(resolve, 20));
            }
            return true;
          })()
        )JS",
        expanded ? "true" : "false")));
  }

  void ShowRightThread() {
    browser()->GetProfile()->GetPrefs()->SetBoolean(
        prefs::kSidePanelHorizontalAlignment, true);
    auto* panel = SidePanelUI::From(browser());
    ASSERT_TRUE(panel);
    panel->Show(SidePanelEntryId::kMagican);
    ASSERT_TRUE(base::test::RunUntil([&] {
      auto* coordinator = MagicanSidePanelCoordinator::From(browser());
      return coordinator && chrome::IsPackagedMagicanUiUrl(
                                coordinator->CommittedPanelUrlForTesting());
    }));
    browser_view()->side_panel()->SetPanelWidth(360);
    browser_view()->side_panel()->InvalidateLayout();
    RunScheduledLayouts();
    ASSERT_TRUE(browser_view()->side_panel()->GetVisible());
    ASSERT_TRUE(browser_view()->side_panel()->IsRightAligned());
    ASSERT_FALSE(browser_view()->side_panel()->bounds().IsEmpty());
  }

  auto PageAndThreadBounds() {
    return std::pair(browser_view()->GetContentsView()->GetBoundsInScreen(),
                     browser_view()->side_panel()->GetBoundsInScreen());
  }

 private:
  base::test::ScopedFeatureList feature_list_;

#if BUILDFLAG(IS_MAC)
 protected:
  // ScopedFeatureList layers on the current FeatureList, so glass is enabled
  // before browser construction without re-initializing feature_list_.
  base::test::ScopedFeatureList glass_features_;
#endif
};

#if BUILDFLAG(IS_MAC)
class LeftLoomGlassBrowserTest : public LeftLoomBrowserTest {
 public:
  LeftLoomGlassBrowserTest() {
    glass_features_.InitAndEnableFeature(features::kGlassFrame);
  }
};
#endif

#if BUILDFLAG(IS_MAC)
IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       ConfirmedSignOutUnmountsAccountChrome) {
  auto* profile = browser()->GetProfile();
  const auto key = reinterpret_cast<uintptr_t>(profile);
  auto& session = startup::GetStartupSession();
  session.Touch(key, startup::MakeCustodyOwner(profile->GetPath()).stable_id);
  session.RequireNativeCustody(key);
  using State = startup::StartupSession::AcquisitionState;
  ASSERT_TRUE(loom());
  ASSERT_TRUE(loom()->web_contents());
  ASSERT_TRUE(browser_view()->HasNotifiersOverlay());
  const auto old_document = loom()->web_contents()->GetWeakPtr();

  session.SetAcquisitionState(key, State::kSignIn);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return !loom()->web_contents() && !browser_view()->HasNotifiersOverlay();
  }));
  EXPECT_FALSE(old_document);
  EXPECT_FALSE(browser_view()->IsLeftLoomRailReserved());
  EXPECT_TRUE(browser_view()->IsLocationBarVisible());

  session.SetAcquisitionState(key, State::kConnecting);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return loom()->web_contents() && browser_view()->HasNotifiersOverlay();
  }));
  EXPECT_FALSE(old_document);

  session.SetAcquisitionState(key, State::kSignInAgain);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return !loom()->web_contents() && !browser_view()->HasNotifiersOverlay();
  }));
}
#endif

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       RailIsTheDefaultAndTopTabsRemainAPreference) {
  auto* profile = browser()->GetProfile();
  auto* prefs = profile->GetPrefs();
  auto* controller = tabs::VerticalTabStripStateController::From(browser());
  ASSERT_TRUE(controller);
  EXPECT_TRUE(prefs->FindPreference(prefs::kVerticalTabsEnabled)
                  ->IsDefaultValue());
  EXPECT_TRUE(controller->ShouldDisplayVerticalTabs());

  controller->SetVerticalTabsEnabled(false);
  EXPECT_FALSE(controller->ShouldDisplayVerticalTabs());
  auto* second = CreateBrowser(profile);
  auto* second_controller = tabs::VerticalTabStripStateController::From(second);
  ASSERT_TRUE(second_controller);
  EXPECT_FALSE(second_controller->ShouldDisplayVerticalTabs());

  prefs->ClearPref(prefs::kVerticalTabsEnabled);
  EXPECT_TRUE(controller->ShouldDisplayVerticalTabs());
  EXPECT_TRUE(second_controller->ShouldDisplayVerticalTabs());
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       StartupAndRestoreKeepBothRailChoices) {
  gfx::ScopedAnimationDurationScaleMode disable(
      gfx::ScopedAnimationDurationScaleMode::ZERO_DURATION);
  auto* profile = browser()->GetProfile();
  auto* prefs = profile->GetPrefs();
  prefs->SetBoolean(prefs::kVerticalTabsEnabled, true);
  const GURL home = GURL(chrome::kPackagedMagicanUiOrigin).Resolve("/home");
  ASSERT_TRUE(embedded_test_server()->Start());
  const GURL web = embedded_test_server()->GetURL("/title1.html");

  for (const char* dock : {"", "none", "loom", "tabs", "both"}) {
    SCOPED_TRACE(dock);
    prefs->SetBoolean(prefs::kVerticalTabsCollapsedState, false);
    auto* window = CreateBrowser(profile);
    auto* view = BrowserView::GetBrowserViewForBrowser(window);
    ASSERT_TRUE(view);
    auto* widget = view->GetWidget();
    widget->SetBounds(gfx::Rect(10, 10, 1440, 850));

    auto* controller = tabs::VerticalTabStripStateController::From(window);
    ASSERT_TRUE(controller);
    ASSERT_TRUE(controller->ShouldDisplayVerticalTabs());
    ASSERT_FALSE(controller->GetPreferredCollapsed());
    auto* tabs_view = view->vertical_tab_strip_region_view_for_testing();
    auto* rail = view->left_loom_rail_for_testing();
    ASSERT_TRUE(tabs_view);
    ASSERT_TRUE(rail);
    ASSERT_TRUE(content::NavigateToURL(view->GetActiveWebContents(), home));

    auto* init = BrowserInitState::From(window);
    ASSERT_TRUE(init);
    init->SetLeftLoomDock(dock);
    ASSERT_TRUE(content::WaitForLoadStop(rail->web_contents()));
    ASSERT_TRUE(content::ExecJs(rail->web_contents(),
                                "location.replace('#ready/still-again');"));
    const std::string_view choice = dock;
    const bool tabs_open = choice == "tabs" || choice == "both";
    const bool loom_open =
        choice.empty() || choice == "loom" || choice == "both";
    ASSERT_TRUE(base::test::RunUntil([&] {
      return rail->GetVisible() && controller->IsCollapsed() != tabs_open &&
             (tabs_view->width() > tabs::kVerticalTabStripCollapsedWidth) ==
                 tabs_open &&
             (rail->width() >= LeftLoomCoordinator::kMinOpenWidth) == loom_open;
    }));
    ASSERT_TRUE(content::NavigateToURL(view->GetActiveWebContents(), web));
    const bool web_tabs_open = choice.empty() || tabs_open;
    const bool web_loom_open = !choice.empty() && loom_open;
    ASSERT_TRUE(base::test::RunUntil([&] {
      return rail->GetVisible() && controller->IsCollapsed() != web_tabs_open &&
             (tabs_view->width() > tabs::kVerticalTabStripCollapsedWidth) ==
                 web_tabs_open &&
             (rail->width() >= LeftLoomCoordinator::kMinOpenWidth) ==
                 web_loom_open;
    }));
    EXPECT_FALSE(controller->GetPreferredCollapsed());
    widget->CloseNow();
  }
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest, LoomPanelSlideUsesSettleToken) {
  if (magican::motion::SystemRequestsStill()) {
    GTEST_SKIP() << "System requests Still motion.";
  }
  ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());
  ASSERT_TRUE(content::ExecJs(loom()->web_contents(),
                              "location.replace('#fold/full');"));
  EXPECT_EQ(browser_view()->LeftRailAnimationDuration(/*peek=*/false),
            magican::motion::kDurBase);
  EXPECT_EQ(browser_view()->LeftRailAnimationDuration(/*peek=*/true),
            magican::motion::kDurQuick);
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       TabsStayBelowToolbarWhenLoomBecomesUnavailable) {
  gfx::ScopedAnimationDurationScaleMode disable(
      gfx::ScopedAnimationDurationScaleMode::ZERO_DURATION);
  auto* view = browser_view();
  view->GetWidget()->SetBounds(gfx::Rect(10, 10, 1440, 850));
  auto* controller = tabs::VerticalTabStripStateController::From(browser());
  ASSERT_TRUE(controller);
  controller->SetVerticalTabsEnabled(true);
  ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());
  auto* strip = view->vertical_tab_strip_region_view_for_testing();
  ASSERT_TRUE(strip);
  ASSERT_TRUE(strip->GetVisible());

  ASSERT_TRUE(content::ExecJs(loom()->web_contents(),
                              "location.replace('#unavailable');"));
  ASSERT_TRUE(base::test::RunUntil([&] { return !loom()->GetVisible(); }));
  EXPECT_TRUE(strip->GetVisible());
  EXPECT_EQ(view->toolbar()->GetBoundsInScreen().bottom(),
            strip->GetBoundsInScreen().y());

  auto* prefs = browser()->GetProfile()->GetPrefs();
  prefs->SetString(magican::theme::kThemeMotionPref, "still");
  const auto duration = view->LeftRailAnimationDuration(/*peek=*/false);
  ASSERT_TRUE(duration.has_value());
  EXPECT_TRUE(duration->is_zero());
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       LoomAlignsWithVerticalTabsAndInsetsToolbar) {
  gfx::ScopedAnimationDurationScaleMode disable(
      gfx::ScopedAnimationDurationScaleMode::ZERO_DURATION);
  browser()->GetProfile()->GetPrefs()->SetBoolean(prefs::kVerticalTabsEnabled,
                                                  true);
  browser_view()->GetWidget()->SetBounds(gfx::Rect(10, 10, 1440, 850));
  ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());
  auto* strip_view =
      browser_view()->vertical_tab_strip_region_view_for_testing();
  ASSERT_TRUE(strip_view);
  ASSERT_TRUE(strip_view->GetVisible());
  auto* controller = tabs::VerticalTabStripStateController::From(browser());
  ASSERT_TRUE(controller);
  const auto check_column = [&] {
    RunScheduledLayouts();
    const gfx::Rect rail = loom()->GetBoundsInScreen();
    const gfx::Rect strip = strip_view->GetBoundsInScreen();
    const gfx::Rect toolbar = browser_view()->toolbar()->GetBoundsInScreen();
    const gfx::Rect window = browser_view()->GetBoundsInScreen();
    EXPECT_EQ(toolbar.bottom(), rail.y());
    EXPECT_EQ(toolbar.bottom(), strip.y());
    EXPECT_EQ(window.bottom(), rail.bottom());
    EXPECT_EQ(window.bottom(), strip.bottom());
    const auto* loom_chrome =
        loom()->background()->AsA<CustomCornersBackground>();
    ASSERT_TRUE(loom_chrome);
    EXPECT_EQ(gfx::RoundedCornersF(loom_chrome->default_radius()),
              browser_view()->multi_contents_view()->GetBackgroundRadii());
    EXPECT_GE(rail.x(), strip.right() + LeftLoomCoordinator::kCompanionRailGap);
    EXPECT_GE(toolbar.x(), rail.right() + LeftLoomCoordinator::kCompanionRailGap);
    EXPECT_GE(browser_view()->GetContentsView()->GetBoundsInScreen().x(),
              rail.right() + LeftLoomCoordinator::kCompanionRailGap);
  };

  controller->RequestCollapse(false);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return !controller->IsCollapsed() &&
           strip_view->width() > tabs::kVerticalTabStripCollapsedWidth;
  }));
  EXPECT_EQ(LeftLoomCoordinator::kFoldedWidth, loom()->width());
  check_column();

  const int pinned_tabs_width = strip_view->width();
  ASSERT_TRUE(content::ExecJs(loom()->web_contents(),
                              "location.replace('#expand/still');"));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return loom()->width() >= LeftLoomCoordinator::kMinOpenWidth; }));
  EXPECT_EQ(pinned_tabs_width, strip_view->width());
  EXPECT_FALSE(controller->IsCollapsed());
  check_column();

  controller->RequestCollapse(true);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return controller->IsCollapsed() &&
           strip_view->width() == tabs::kVerticalTabStripCollapsedWidth;
  }));
  EXPECT_GE(loom()->width(), LeftLoomCoordinator::kMinOpenWidth);
  check_column();

  ASSERT_TRUE(content::ExecJs(loom()->web_contents(),
                              "location.replace('#fold/still-again');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return controller->IsCollapsed() &&
           strip_view->width() == tabs::kVerticalTabStripCollapsedWidth &&
           loom()->width() == LeftLoomCoordinator::kFoldedWidth;
  }));
  check_column();
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       LoomStartsBelowHorizontalTabsAndInsetsToolbar) {
  gfx::ScopedAnimationDurationScaleMode disable(
      gfx::ScopedAnimationDurationScaleMode::ZERO_DURATION);
  browser()->GetProfile()->GetPrefs()->SetBoolean(prefs::kVerticalTabsEnabled,
                                                  false);
  browser_view()->GetWidget()->SetBounds(gfx::Rect(10, 10, 1440, 850));
  ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());
  ASSERT_TRUE(browser_view()->tab_strip_view()->GetVisible());
  const gfx::Rect tabs = browser_view()->tab_strip_view()->GetBoundsInScreen();
  for (const bool expanded : {false, true}) {
    if (expanded) {
      ASSERT_TRUE(content::ExecJs(loom()->web_contents(),
                                  "location.replace('#expand/still');"));
      ASSERT_TRUE(base::test::RunUntil([&] {
        return loom()->width() >= LeftLoomCoordinator::kMinOpenWidth;
      }));
    }
    RunScheduledLayouts();
    const gfx::Rect rail = loom()->GetBoundsInScreen();
    const gfx::Rect toolbar = browser_view()->toolbar()->GetBoundsInScreen();
    EXPECT_EQ(rail.y(), toolbar.bottom());
    EXPECT_EQ(tabs, browser_view()->tab_strip_view()->GetBoundsInScreen());
    EXPECT_EQ(rail.bottom(), browser_view()->GetBoundsInScreen().bottom());
    EXPECT_GE(toolbar.x(), rail.right());
    const auto* loom_chrome =
        loom()->background()->AsA<CustomCornersBackground>();
    ASSERT_TRUE(loom_chrome);
    EXPECT_EQ(gfx::RoundedCornersF(loom_chrome->default_radius()),
              browser_view()->multi_contents_view()->GetBackgroundRadii());
  }
}

#if BUILDFLAG(IS_MAC)
IN_PROC_BROWSER_TEST_F(LeftLoomGlassBrowserTest,
                       PageCardCornersMatchLoomRailInGlassMode) {
  if (base::mac::MacOSMajorVersion() < 26 || !features::IsGlassFrameEnabled()) {
    GTEST_SKIP() << "Glass frame requires macOS 26 or later.";
  }
  gfx::ScopedAnimationDurationScaleMode disable(
      gfx::ScopedAnimationDurationScaleMode::ZERO_DURATION);
  browser()->GetProfile()->GetPrefs()->SetBoolean(prefs::kVerticalTabsEnabled,
                                                  true);
  browser_view()->GetWidget()->SetBounds(gfx::Rect(10, 10, 1440, 850));
  ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  auto* glass = GlassFrameService::GetInstance();
  ASSERT_TRUE(glass);
  ASSERT_TRUE(glass->IsBrowserWindowEligible(browser()));
  RunScheduledLayouts();
  const auto* loom_chrome =
      loom()->background()->AsA<CustomCornersBackground>();
  ASSERT_TRUE(loom_chrome);
  EXPECT_EQ(gfx::RoundedCornersF(loom_chrome->default_radius()),
            browser_view()->multi_contents_view()->GetBackgroundRadii());
}
#endif

void LeftLoomBrowserTest::CheckDockToggleFromPeek(bool packaged) {
  gfx::ScopedAnimationDurationScaleMode disable(
      gfx::ScopedAnimationDurationScaleMode::ZERO_DURATION);
  auto* view = browser_view();
  auto* widget = view->GetWidget();
  widget->SetBounds(gfx::Rect(10, 10, 1440, 850));
  auto* controller = tabs::VerticalTabStripStateController::From(browser());
  ASSERT_TRUE(controller);
  controller->SetVerticalTabsEnabled(true);
  ASSERT_TRUE(loom());
  auto* contents = loom()->web_contents();
  ASSERT_TRUE(contents);
  if (packaged) {
    ASSERT_TRUE(content::WaitForLoadStop(contents));
    ASSERT_TRUE(content::ExecJs(contents, R"JS(
      (async () => {
        const until = async (condition) => {
          const deadline = performance.now() + 5000;
          while (!condition()) {
            if (performance.now() > deadline) throw Error('Loom did not render');
            await new Promise(resolve => setTimeout(resolve, 20));
          }
        };
        // Wait for the shipped route to mount. Its real refresh and readiness
        // logic run against these scoped engine replies.
        await until(() => document.querySelector('.loom-unavailable'));
        window.fetch = async (input) => {
          const target = input instanceof Request ? input.url : input;
          const path = new URL(target, location.href).pathname;
          if (path === '/api/magician/v2/auth/session') {
            return Response.json({principal:'loom-test', workspace:'test-space'});
          }
          if (path === '/api/magician/v2/ui/preferences') {
            return Response.json({display_mode:'work'});
          }
          if (path === '/api/magician/v2/agents') {
            return Response.json({agents:[{definition:{
              agent_id:'loom-helper', name:'Loom helper'
            }}]});
          }
          if (path === '/api/magician/v2/chat/sessions') {
            return Response.json({sessions:[{
              id:'loom-thread', agent_id:'loom-helper', title:'Loom conversation',
              principal:'loom-test', workspace:'test-space', history_lane:'personal',
              ui_thread_id:'general', updated_at:Date.now()
            }]});
          }
          return new Response(null, {status:503});
        };
        const key = 'magician:auth:scoped-bearer';
        localStorage.setItem(key, 'loom-browser-test');
        window.dispatchEvent(new StorageEvent('storage', {key}));
        await until(() => document.getElementById('loom-dock-toggle'));
        await until(() => document.querySelector('.profile > .agent-avatar') &&
                          document.querySelector('.conversation-icon .stack-member'));
      })()
    )JS"));
  } else {
    content::URLDataSource::Add(browser()->GetProfile(),
                                std::make_unique<DockContractDocument>());
    ASSERT_TRUE(content::NavigateToURL(
        contents, GURL("chrome-untrusted://magican-app/loom?left-loom=1")));
    ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());
    // This case only tests Chromium's documented fragment contract.
    ASSERT_TRUE(content::ExecJs(contents, R"JS(
      const chevron = document.createElement('button');
      chevron.id = 'loom-contract-toggle';
      chevron.textContent = 'Toggle Loom';
      chevron.style.cssText = 'position:fixed;inset:0 auto auto 8px;z-index:999';
      chevron.onclick = () => location.replace('#toggle/still');
      document.body.append(chevron);
    )JS"));
  }
  const std::string_view toggle_id =
      packaged ? "loom-dock-toggle" : "loom-contract-toggle";
  auto* tabs_view = view->vertical_tab_strip_region_view_for_testing();
  ASSERT_TRUE(tabs_view);
  controller->RequestCollapse(false);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return !controller->IsCollapsed() &&
           tabs_view->width() > tabs::kVerticalTabStripCollapsedWidth &&
           loom()->width() == LeftLoomCoordinator::kFoldedWidth;
  }));
  ASSERT_FALSE(controller->GetPreferredCollapsed());
  ASSERT_FALSE(tabs_view->IsExpandedOnHover());
  auto* init = BrowserInitState::From(browser());
  ASSERT_TRUE(init);
  ASSERT_EQ("tabs", init->left_loom_dock());
  if (packaged) {
    ASSERT_NO_FATAL_FAILURE(WaitForShippedChevronWidth(/*expanded=*/false));
  }

  const int pinned_tabs_width = tabs_view->width();
  if (packaged) {
    ASSERT_TRUE(content::ExecJs(contents, R"JS(
      const scroller = document.getElementById('loom-contents');
      window.loomCentre = selector => {
        const bounds = document.querySelector(selector).getBoundingClientRect();
        return bounds.x + bounds.width / 2;
      };
      window.loomLayout = () => {
        const header = document.getElementById('loom-running-heading');
        const icon = document.querySelector('.room-icon');
        const toggle = document.getElementById('loom-dock-toggle');
        const roomIcon = icon.getBoundingClientRect();
        const toggleIcon = toggle.getBoundingClientRect();
        return [
          header.offsetHeight, roomIcon.x, roomIcon.width,
          toggleIcon.x + toggleIcon.width / 2,
          scroller.clientWidth, scroller.scrollHeight, scroller.scrollTop,
          window.loomCentre('.profile > .agent-avatar'),
          window.loomCentre('.conversation-icon .stack-member')
        ];
      };
      scroller.scrollTop = 80;
      window.foldedLoomLayout = window.loomLayout();
    )JS"));
    EXPECT_EQ(true, content::EvalJs(contents, R"JS(
      const [, left, width, chevron, , , , crew, conversation] =
          window.foldedLoomLayout;
      width === 40 && Math.abs(left + width / 2 - chevron) < 0.5 &&
          Math.abs(crew - conversation) < 0.5 &&
          Math.abs(crew - chevron) < 0.5;
    )JS"));
    EXPECT_EQ(true, content::EvalJs(contents, R"JS(
      const crewSearch = document.getElementById('next-crew-search');
      const field = crewSearch.closest('.crew-field');
      field.inert && field.getBoundingClientRect().left >= window.innerWidth;
    )JS"));
  }
  const auto chevron_position =
      content::GetCenterCoordinatesOfElementWithId(contents, toggle_id);
  view->OpenLeftLoomPeekForTesting();
  ASSERT_TRUE(base::test::RunUntil([&] {
    return loom()->width() == LeftLoomCoordinator::kDefaultWidth;
  }));
  ASSERT_EQ(pinned_tabs_width, tabs_view->width());
  if (packaged) {
    ASSERT_NO_FATAL_FAILURE(WaitForShippedChevronWidth(/*expanded=*/true));
    EXPECT_EQ(true, content::EvalJs(contents, R"JS(
      JSON.stringify(window.foldedLoomLayout) === JSON.stringify(window.loomLayout())
    )JS"));
    EXPECT_EQ("Open Loom", content::EvalJs(contents, R"JS(
      document.querySelector('#loom-dock-toggle').getAttribute('aria-label')
    )JS"));
  }
  EXPECT_EQ(false, content::EvalJs(contents, R"JS(
    document.documentElement.hasAttribute('data-magican-loom-docked')
  )JS"));
  EXPECT_EQ(chevron_position, content::GetCenterCoordinatesOfElementWithId(
                                  contents, toggle_id));

  content::SimulateEndOfPaintHoldingOnPrimaryMainFrame(contents);
  content::SimulateMouseClickOrTapElementWithId(contents, toggle_id);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return init->left_loom_dock() == "both" &&
           loom()->width() == LeftLoomCoordinator::kDefaultWidth;
  }));
  view->MoveLeftRailPointerForTesting(
      view->GetContentsView()->GetBoundsInScreen().CenterPoint());
  base::RunLoop().RunUntilIdle();
  EXPECT_EQ("both", init->left_loom_dock());
  EXPECT_EQ(LeftLoomCoordinator::kDefaultWidth, loom()->width());
  EXPECT_EQ(pinned_tabs_width, tabs_view->width());
  EXPECT_FALSE(controller->GetPreferredCollapsed());
  EXPECT_EQ(true, content::EvalJs(contents, R"JS(
    document.documentElement.hasAttribute('data-magican-loom-docked')
  )JS"));

  controller->RequestCollapse(true);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return init->left_loom_dock() == "loom" && controller->IsCollapsed() &&
           tabs_view->width() == tabs::kVerticalTabStripCollapsedWidth;
  }));
  EXPECT_EQ(LeftLoomCoordinator::kDefaultWidth, loom()->width());

  auto* expand_tabs = views::ElementTrackerViews::GetInstance()
                          ->GetUniqueViewAs<views::LabelButton>(
                              kVerticalTabStripCollapseButtonElementId,
                              views::ElementTrackerViews::GetContextForWidget(
                                  widget));
  ASSERT_TRUE(expand_tabs);
  views::test::ButtonTestApi(expand_tabs).NotifyDefaultMouseClick();
  ASSERT_TRUE(base::test::RunUntil([&] {
    return init->left_loom_dock() == "both" && !controller->IsCollapsed() &&
           tabs_view->width() == pinned_tabs_width;
  }));
  EXPECT_EQ(LeftLoomCoordinator::kDefaultWidth, loom()->width());
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest, DockToggleFragmentPinsAPeekingLoom) {
  CheckDockToggleFromPeek(/*packaged=*/false);
}

#if defined(MAGICAN_HAS_PACKAGED_UI_TEST_ASSETS)
IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       ShippedChevronPinsLoomEvenWhenItIsAlreadyPeeking) {
  CheckDockToggleFromPeek(/*packaged=*/true);
}
#endif

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       TabsPeekOverOpenLoomKeepsItsBoundsAndReceivesInput) {
  auto rich_animation = gfx::AnimationTestApi::SetRichAnimationRenderMode(
      gfx::Animation::RichAnimationRenderMode::FORCE_ENABLED);
  auto reduced_motion =
      gfx::AnimationTestApi::SetPrefersReducedMotionForTesting(false);
  gfx::ScopedAnimationDurationScaleMode duration(
      gfx::ScopedAnimationDurationScaleMode::NON_ZERO_DURATION);
  auto* view = browser_view();
  view->GetWidget()->SetBounds(gfx::Rect(10, 10, 1440, 850));
  auto* controller = tabs::VerticalTabStripStateController::From(browser());
  ASSERT_TRUE(controller);
  controller->SetVerticalTabsEnabled(true);
  ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());
  auto* tabs_view = view->vertical_tab_strip_region_view_for_testing();
  ASSERT_TRUE(tabs_view);
  controller->RequestCollapse(false);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return !controller->IsCollapsed() &&
           tabs_view->width() > tabs::kVerticalTabStripCollapsedWidth;
  }));
  view->SetFocusToLocationBar(/*is_user_initiated=*/true);
  // Expanding the Loom leaves the pinned Tabs rail alone.
  ASSERT_FALSE(tabs_view->IsExpandedOnHover());
  ASSERT_TRUE(content::ExecJs(loom()->web_contents(),
                              "location.replace('#expand/full');"));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return loom()->width() == LeftLoomCoordinator::kDefaultWidth; }));
  EXPECT_FALSE(controller->IsCollapsed());
  controller->RequestCollapse(true);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return controller->IsCollapsed() &&
           tabs_view->width() == tabs::kVerticalTabStripCollapsedWidth;
  }));
  ASSERT_FALSE(tabs_view->IsExpandedOnHover());

  auto* tab = tabs_view->GetDefaultFocusableChild();
  ASSERT_TRUE(tab);
  auto* root = view->GetWidget()->GetRootView();
  gfx::Point tab_point = tab->GetLocalBounds().CenterPoint();
  views::View::ConvertPointToTarget(tab, root, &tab_point);
  auto* target = root->GetEventHandlerForPoint(tab_point);
  ASSERT_TRUE(target);
  ASSERT_NE(target, tabs_view);
  ASSERT_TRUE(tab->Contains(target));
  gfx::Point loom_point = loom()->GetLocalBounds().CenterPoint();
  views::View::ConvertPointToTarget(loom(), root, &loom_point);
  auto move_pointer = [root](const gfx::Point& point, int flags) {
    ui::MouseEvent event(ui::EventType::kMouseMoved, point, point,
                         ui::EventTimeForNow(), flags, 0);
    root->OnMouseMoved(event);
  };
  const auto page_bounds = view->GetContentsView()->GetBoundsInScreen();
  const auto loom_bounds = loom()->GetBoundsInScreen();
  move_pointer(loom_point, ui::EF_NONE);
  EXPECT_FALSE(tabs_view->IsExpandedOnHover());
  move_pointer(tab_point, ui::EF_IS_SYNTHESIZED);
  EXPECT_FALSE(tabs_view->IsExpandedOnHover());

  // Probe the peek without depending on the OS cursor or dwell timer.
  move_pointer(tab_point, ui::EF_NONE);
  auto fresh_lock =
      tabs_view->GetExpandOnHoverLock(ExpandOnHoverLockType::kKeepExpanded);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return tabs_view->IsExpandedOnHover() &&
           tabs_view->width() > tabs::kVerticalTabStripCollapsedWidth;
  }));
  EXPECT_EQ(page_bounds, view->GetContentsView()->GetBoundsInScreen());
  EXPECT_EQ(loom_bounds, loom()->GetBoundsInScreen());
  const gfx::Rect overlap =
      gfx::IntersectRects(tabs_view->GetBoundsInScreen(), loom_bounds);
  ASSERT_FALSE(overlap.IsEmpty());
  auto* peek_target = root->GetEventHandlerForPoint(
      views::View::ConvertPointFromScreen(root, overlap.CenterPoint()));
  ASSERT_TRUE(peek_target);
  EXPECT_TRUE(tabs_view->Contains(peek_target));
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       ReservesBlankRailThenShowsSkeletonUntilReady) {
  auto* profile = browser()->GetProfile();
  content::URLDataSource::Add(profile,
                              std::make_unique<DockContractDocument>());
  const GURL loom_url("chrome-untrusted://magican-app/loom?left-loom=1");
  for (const bool new_window : {false, true}) {
    SCOPED_TRACE(new_window);
    auto* window = new_window ? CreateBrowser(profile) : browser();
    auto* view = BrowserView::GetBrowserViewForBrowser(window);
    ASSERT_TRUE(view);
    view->GetWidget()->SetBounds(gfx::Rect(10, 10, 1440, 850));
    auto* rail = view->left_loom_rail_for_testing();
    ASSERT_TRUE(rail);
    auto* contents = rail->web_contents();
    ASSERT_TRUE(contents);
    if (new_window) {
      ASSERT_TRUE(content::WaitForLoadStop(contents));
      ASSERT_EQ(loom_url, contents->GetLastCommittedURL());
      ASSERT_TRUE(base::test::RunUntil([&] { return rail->GetVisible(); }));
      EXPECT_EQ(LeftLoomCoordinator::kFoldedWidth, rail->width());
      EXPECT_FALSE(rail->holder()->GetVisible());
    } else {
      ASSERT_TRUE(content::NavigateToURL(contents, loom_url));
    }
    EXPECT_FALSE(view->IsLeftLoomRailReserved());
    EXPECT_FALSE(rail->holder()->GetVisible());
    ASSERT_TRUE(base::test::RunUntil(
        [&] { return IsLeftLoomSkeletonVisibleForTesting(*rail); }));
    EXPECT_FALSE(rail->holder()->GetVisible());

    ASSERT_TRUE(content::ExecJs(contents, "location.replace('#ready/still');"));
    ASSERT_TRUE(base::test::RunUntil([&] {
      return rail->holder()->GetVisible() && view->IsLeftLoomRailReserved();
    }));
    EXPECT_FALSE(IsLeftLoomSkeletonVisibleForTesting(*rail));
    EXPECT_EQ(true, content::EvalJs(contents, R"JS(
      document.documentElement.hasAttribute('data-magican-loom-revealed')
    )JS"));
    if (new_window) {
      view->GetWidget()->CloseNow();
    }
  }
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest, LiteHomeDoesNotExpandTheLoom) {
  content::URLDataSource::Add(browser()->GetProfile(),
                              std::make_unique<DockContractDocument>());
  auto* view = BrowserView::GetBrowserViewForBrowser(browser());
  ASSERT_TRUE(view);
  view->GetWidget()->SetBounds(gfx::Rect(10, 10, 1440, 850));
  auto* rail = view->left_loom_rail_for_testing();
  ASSERT_TRUE(rail);
  auto* loom = rail->web_contents();
  ASSERT_TRUE(loom);
  ASSERT_TRUE(content::NavigateToURL(
      loom, GURL("chrome-untrusted://magican-app/loom?left-loom=1")));
  auto* feed = browser()->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(content::NavigateToURL(
      feed, GURL("chrome-untrusted://magican-app/home")));

  // Lite leaves a folded rail folded. It does not open the Loom on a new tab.
  ASSERT_TRUE(content::ExecJs(loom, "location.replace('#ready/still/lite');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return view->IsLeftLoomRailReserved() && rail->holder()->GetVisible();
  }));
  EXPECT_EQ(LeftLoomCoordinator::kFoldedWidth, rail->width());

  ASSERT_TRUE(content::ExecJs(loom, "location.replace('#ready/still/work');"));
  EXPECT_TRUE(base::test::RunUntil(
      [&] { return rail->width() >= LeftLoomCoordinator::kMinOpenWidth; }));
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest, LiteLeavesAnOpenLoomOpen) {
  gfx::ScopedAnimationDurationScaleMode disable(
      gfx::ScopedAnimationDurationScaleMode::ZERO_DURATION);
  content::URLDataSource::Add(browser()->GetProfile(),
                              std::make_unique<DockContractDocument>());
  auto* view = BrowserView::GetBrowserViewForBrowser(browser());
  ASSERT_TRUE(view);
  view->GetWidget()->SetBounds(gfx::Rect(10, 10, 1440, 850));
  auto* rail = view->left_loom_rail_for_testing();
  ASSERT_TRUE(rail);
  auto* loom = rail->web_contents();
  ASSERT_TRUE(loom);
  ASSERT_TRUE(content::NavigateToURL(
      loom, GURL("chrome-untrusted://magican-app/loom?left-loom=1")));
  ASSERT_TRUE(content::NavigateToURL(
      browser()->GetTabStripModel()->GetActiveWebContents(),
      GURL("chrome-untrusted://magican-app/home")));

  ASSERT_TRUE(content::ExecJs(loom, "location.replace('#ready/still/work');"));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return rail->width() >= LeftLoomCoordinator::kMinOpenWidth; }));

  // A saved folded dock must not fold the Loom when the switch moves to Lite.
  auto* init = BrowserInitState::From(browser());
  ASSERT_TRUE(init);
  init->SetLeftLoomDock("tabs");
  ASSERT_TRUE(content::ExecJs(loom, "location.replace('#ready/still/lite');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return view->IsLeftLoomRailReserved() && rail->holder()->GetVisible();
  }));
  EXPECT_GE(rail->width(), LeftLoomCoordinator::kMinOpenWidth);
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest, WorkSwapsHomeAndWebRails) {
  gfx::ScopedAnimationDurationScaleMode disable(
      gfx::ScopedAnimationDurationScaleMode::ZERO_DURATION);
  auto* profile = browser()->GetProfile();
  profile->GetPrefs()->SetBoolean(prefs::kVerticalTabsEnabled, true);
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* window = CreateBrowser(profile);
  auto* view = BrowserView::GetBrowserViewForBrowser(window);
  ASSERT_TRUE(view);
  view->GetWidget()->SetBounds(gfx::Rect(10, 10, 1440, 850));
  auto* controller = tabs::VerticalTabStripStateController::From(window);
  ASSERT_TRUE(controller);
  ASSERT_TRUE(controller->ShouldDisplayVerticalTabs());
  auto* tabs_view = view->vertical_tab_strip_region_view_for_testing();
  auto* rail = view->left_loom_rail_for_testing();
  ASSERT_TRUE(tabs_view);
  ASSERT_TRUE(rail);
  const GURL home = GURL(chrome::kPackagedMagicanUiOrigin).Resolve("/home");
  ASSERT_TRUE(content::NavigateToURL(view->GetActiveWebContents(), home));
  ASSERT_TRUE(content::WaitForLoadStop(rail->web_contents()));
  ASSERT_TRUE(content::ExecJs(rail->web_contents(),
                              "location.replace('#ready/still/work');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return rail->width() >= LeftLoomCoordinator::kMinOpenWidth &&
           controller->IsCollapsed() &&
           tabs_view->width() == tabs::kVerticalTabStripCollapsedWidth;
  }));

  ASSERT_TRUE(content::NavigateToURL(
      view->GetActiveWebContents(),
      embedded_test_server()->GetURL("/title1.html")));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return rail->width() == LeftLoomCoordinator::kFoldedWidth &&
           !controller->IsCollapsed() &&
           tabs_view->width() > tabs::kVerticalTabStripCollapsedWidth;
  }));
  view->GetWidget()->CloseNow();
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest, PowerKeepsBothRailsOpen) {
  gfx::ScopedAnimationDurationScaleMode disable(
      gfx::ScopedAnimationDurationScaleMode::ZERO_DURATION);
  auto* profile = browser()->GetProfile();
  profile->GetPrefs()->SetBoolean(prefs::kVerticalTabsEnabled, true);
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* window = CreateBrowser(profile);
  auto* view = BrowserView::GetBrowserViewForBrowser(window);
  ASSERT_TRUE(view);
  // Wide enough that the 800 px page budget can hold both open rails.
  view->GetWidget()->SetBounds(gfx::Rect(10, 10, 2000, 1000));
  auto* controller = tabs::VerticalTabStripStateController::From(window);
  ASSERT_TRUE(controller);
  ASSERT_TRUE(controller->ShouldDisplayVerticalTabs());
  auto* tabs_view = view->vertical_tab_strip_region_view_for_testing();
  auto* rail = view->left_loom_rail_for_testing();
  ASSERT_TRUE(tabs_view);
  ASSERT_TRUE(rail);
  ASSERT_TRUE(content::WaitForLoadStop(rail->web_contents()));
  ASSERT_TRUE(content::NavigateToURL(
      view->GetActiveWebContents(),
      embedded_test_server()->GetURL("/title1.html")));
  ASSERT_TRUE(content::ExecJs(rail->web_contents(),
                              "location.replace('#ready/still/power');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return rail->width() >= LeftLoomCoordinator::kMinOpenWidth &&
           !controller->IsCollapsed() &&
           tabs_view->width() > tabs::kVerticalTabStripCollapsedWidth;
  }));

  const GURL home = GURL(chrome::kPackagedMagicanUiOrigin).Resolve("/home");
  ASSERT_TRUE(content::NavigateToURL(view->GetActiveWebContents(), home));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return rail->width() >= LeftLoomCoordinator::kMinOpenWidth &&
           !controller->IsCollapsed() &&
           tabs_view->width() > tabs::kVerticalTabStripCollapsedWidth;
  }));
  view->GetWidget()->CloseNow();
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       StandaloneLoomHandsOffOnlyWhenTheRailIsReady) {
  content::URLDataSource::Add(browser()->GetProfile(),
                              std::make_unique<DockContractDocument>());
  ASSERT_TRUE(loom());
  const GURL rail_url("chrome-untrusted://magican-app/loom?left-loom=1");
  ASSERT_TRUE(content::NavigateToURL(loom()->web_contents(), rail_url));
  auto* view = browser_view();
  view->GetWidget()->SetBounds(gfx::Rect(10, 10, 1440, 850));
  view->GetWidget()->Activate();
  ASSERT_TRUE(base::test::RunUntil([&] { return view->GetWidget()->IsActive(); }));
  auto* tab = view->GetActiveWebContents();
  const GURL standalone("chrome-untrusted://magican-app/loom");
  ASSERT_FALSE(view->HasReadyLeftLoom());
  ASSERT_TRUE(content::NavigateToURL(tab, standalone));

  ASSERT_TRUE(content::ExecJs(loom()->web_contents(),
                              "location.replace('#ready/still/work');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return tab->GetLastCommittedURL() == GURL("magican://feed");
  }));
  EXPECT_TRUE(loom()->IsDrawn());

  const GURL deep_link("chrome-untrusted://magican-app/loom?thread=planning");
  ASSERT_TRUE(content::NavigateToURL(tab, deep_link));
  EXPECT_EQ(deep_link, tab->GetPrimaryMainFrame()->GetLastCommittedURL());
}

#if BUILDFLAG(IS_MAC)
IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       DedicatedLoomReadsItsWindowAuthority) {
  content::URLDataSource::Add(browser()->GetProfile(),
                              std::make_unique<DockContractDocument>());
  ASSERT_TRUE(loom());
  auto* contents = loom()->web_contents();
  ASSERT_TRUE(contents);
  ASSERT_TRUE(content::NavigateToURL(
      contents, GURL("chrome-untrusted://magican-app/loom?left-loom=1")));
  constexpr char kReadIdentity[] = R"JS(
    new Promise(resolve => {
      function read() {
        const host = window.magicanHost;
        if (!host?.workspaceIdentity) return;
        removeEventListener('magicanhostready', read);
        host.workspaceIdentity().then(reply =>
          resolve([reply.ok, reply.required, reply.bound].join(',')));
      }
      addEventListener('magicanhostready', read);
      read();
    });
  )JS";
  EXPECT_EQ("true,false,false", content::EvalJs(contents, kReadIdentity));

  auto* init = BrowserInitState::From(browser());
  ASSERT_TRUE(init);
  ASSERT_TRUE(
      init->RestoreImportedMagicanWorkspace({.principal = "owner",
                                             .workspace_id = "review",
                                             .sign_in_set_id = "personal",
                                             .generation = "current"}));
  EXPECT_EQ("true,true,false", content::EvalJs(contents, kReadIdentity));
}
#endif  // BUILDFLAG(IS_MAC)

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest, DedicatedViewConfinesItsDocument) {
  ASSERT_TRUE(loom());
  auto* contents = loom()->web_contents();
  ASSERT_TRUE(contents);
  ASSERT_TRUE(content::WaitForLoadStop(contents));
  const GURL before = contents->GetLastCommittedURL();
  ASSERT_TRUE(chrome::IsPackagedMagicanUiUrl(before));
  EXPECT_EQ(before.path(), "/loom");
  EXPECT_EQ(before.query(), "left-loom=1");

  ASSERT_TRUE(embedded_test_server()->Start());
  for (const GURL& target :
       {GURL("about:blank"), GURL("chrome-untrusted://magican-app/loom"),
        GURL("chrome-untrusted://magican-app/work"),
        embedded_test_server()->GetURL("/title1.html")}) {
    content::TestNavigationObserver observer(contents);
    contents->GetController().LoadURLWithParams(
        content::NavigationController::LoadURLParams(target));
    observer.Wait();
    EXPECT_FALSE(observer.last_navigation_succeeded());
    EXPECT_EQ(contents->GetLastCommittedURL(), before);
  }
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       ActiveAppTracksAliasedTabAndPreservesWebTab) {
  content::URLDataSource::Add(browser()->GetProfile(),
                              std::make_unique<DockContractDocument>());
  ASSERT_TRUE(loom());
  auto* rail = loom()->web_contents();
  ASSERT_TRUE(rail);
  ASSERT_TRUE(content::NavigateToURL(
      rail, GURL("chrome-untrusted://magican-app/loom?left-loom=1")));

  auto* view = browser_view();
  auto* tab = view->GetActiveWebContents();
  ASSERT_TRUE(tab);
  const GURL alias("magican://notes?view=recent#section");
  const GURL notes("chrome-untrusted://magican-app/notes?view=recent#section");
  // NavigateToURL compares the tab's virtual URL. The frame retains the
  // packaged URL that Loom needs for selection and tab reuse.
  ASSERT_TRUE(content::NavigateToURL(tab, alias));
  ASSERT_EQ(notes, tab->GetPrimaryMainFrame()->GetLastCommittedURL());

  constexpr char kWaitForActiveApp[] = R"JS(
    (async () => {
      const deadline = performance.now() + 5000;
      while ((document.documentElement.dataset.magicanActiveApp ?? '') !== $1) {
        if (performance.now() > deadline) return false;
        await new Promise(resolve => setTimeout(resolve, 20));
      }
      return true;
    })()
  )JS";
  ASSERT_EQ(true,
            content::EvalJs(rail, content::JsReplace(kWaitForActiveApp,
                                                     "/notes?view=recent")));

  const GURL work("chrome-untrusted://magican-app/work");
  ASSERT_TRUE(content::ExecJs(rail, "location.replace('#open/%2Fwork');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    auto* active = view->GetActiveWebContents();
    return active &&
           active->GetPrimaryMainFrame()->GetLastCommittedURL() == work;
  }));
  ASSERT_EQ(tab, view->GetActiveWebContents());

  ASSERT_TRUE(embedded_test_server()->Start());
  const GURL ordinary = embedded_test_server()->GetURL("/title1.html");
  ASSERT_TRUE(content::NavigateToURL(tab, ordinary));
  ASSERT_EQ(true,
            content::EvalJs(rail, content::JsReplace(kWaitForActiveApp, "")));

  ASSERT_TRUE(content::ExecJs(rail, "location.replace('#open/%2Fnotes');"));
  const GURL notes_root("chrome-untrusted://magican-app/notes");
  ASSERT_TRUE(base::test::RunUntil([&] {
    auto* active = view->GetActiveWebContents();
    return active && active != tab &&
           active->GetPrimaryMainFrame()->GetLastCommittedURL() == notes_root;
  }));
  EXPECT_EQ(ordinary, tab->GetLastCommittedURL());
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       InstalledAppSurfaceKeepsItsOwnTab) {
  content::URLDataSource::Add(browser()->GetProfile(),
                              std::make_unique<DockContractDocument>());
  ASSERT_TRUE(loom());
  auto* rail = loom()->web_contents();
  ASSERT_TRUE(content::NavigateToURL(
      rail, GURL("chrome-untrusted://magican-app/loom?left-loom=1")));
  auto* tabs = browser()->GetTabStripModel();
  auto* product_tab = tabs->GetActiveWebContents();
  ASSERT_TRUE(product_tab);
  ASSERT_TRUE(content::NavigateToURL(product_tab, GURL("magican://notes")));
  const int count = tabs->count();

  const GURL app_url("chrome-untrusted://magican-app/apps/invoices/records");
  ASSERT_TRUE(content::ExecJs(
      rail, "location.replace('#open/%2Fapps%2Finvoices%2Frecords');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    auto* active = tabs->GetActiveWebContents();
    return active &&
           active->GetPrimaryMainFrame()->GetLastCommittedURL() == app_url;
  }));
  auto* installed_tab = tabs->GetActiveWebContents();
  EXPECT_NE(product_tab, installed_tab);
  EXPECT_EQ(count + 1, tabs->count());
  EXPECT_EQ("/notes",
            product_tab->GetPrimaryMainFrame()->GetLastCommittedURL().path());

  const GURL updates("chrome-untrusted://magican-app/apps/updates");
  ASSERT_TRUE(content::ExecJs(rail,
                             "location.replace('#open/%2Fapps%2Fupdates');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    auto* active = tabs->GetActiveWebContents();
    return active &&
           active->GetPrimaryMainFrame()->GetLastCommittedURL() == updates;
  }));
  EXPECT_EQ(app_url,
            installed_tab->GetPrimaryMainFrame()->GetLastCommittedURL());
  EXPECT_EQ(count + 2, tabs->count());

  ASSERT_TRUE(content::ExecJs(
      rail, "location.replace('#open/%2Fapps%2Finvoices%2Frecords');"));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return tabs->GetActiveWebContents() == installed_tab; }));
  EXPECT_EQ(count + 2, tabs->count());
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest, HomeReusesTheExistingFeedTab) {
  content::URLDataSource::Add(browser()->GetProfile(),
                              std::make_unique<DockContractDocument>());
  ASSERT_TRUE(loom());
  ASSERT_TRUE(content::NavigateToURL(
      loom()->web_contents(),
      GURL("chrome-untrusted://magican-app/loom?left-loom=1")));
  auto* view = browser_view();
  view->GetWidget()->SetBounds(gfx::Rect(10, 10, 1440, 850));
  ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());
  auto* tabs = browser()->GetTabStripModel();
  auto* feed = tabs->GetActiveWebContents();
  ASSERT_TRUE(feed);
  const GURL public_feed("magican://feed");

  // Force the old direct packaged document instead of going through the
  // public URL rewrite. Existing tabs can still have this location.
  ASSERT_TRUE(content::NavigateToURL(
      feed, GURL("chrome-untrusted://magican-app/home")));
  EXPECT_EQ("/home", feed->GetPrimaryMainFrame()->GetLastCommittedURL().path());
  EXPECT_EQ(public_feed,
            view->GetLocationBarView()->GetLocationBarModel()->GetURL());

  ASSERT_TRUE(embedded_test_server()->Start());
  const GURL ordinary = embedded_test_server()->GetURL("/title1.html");
  ASSERT_TRUE(AddTabAtIndex(1, ordinary, ui::PAGE_TRANSITION_TYPED));
  ASSERT_NE(feed, tabs->GetActiveWebContents());
  const int count = tabs->count();
  ASSERT_TRUE(content::ExecJs(loom()->web_contents(),
                             "location.replace('#open/%2Fdrops');"));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return tabs->GetActiveWebContents() == feed; }));
  EXPECT_EQ(count, tabs->count());
  EXPECT_EQ("/home", feed->GetPrimaryMainFrame()->GetLastCommittedURL().path());
  EXPECT_EQ(public_feed,
            view->GetLocationBarView()->GetLocationBarModel()->GetURL());
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest, OffTheRecordWindowHasNoLoomHost) {
  auto* private_view =
      BrowserView::GetBrowserViewForBrowser(CreateIncognitoBrowser());
  ASSERT_TRUE(private_view);
  EXPECT_FALSE(private_view->left_loom_rail_for_testing());
  EXPECT_FALSE(private_view->HasLeftLoomShortcut());
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       BothPeeksPreservePageAndThreadAndRestoreFocus) {
  gfx::ScopedAnimationDurationScaleMode disable(
      gfx::ScopedAnimationDurationScaleMode::ZERO_DURATION);
  auto* view = browser_view();
  view->GetWidget()->SetBounds(gfx::Rect(10, 10, 1440, 850));
  auto* tabs_controller =
      tabs::VerticalTabStripStateController::From(browser());
  ASSERT_TRUE(tabs_controller);
  tabs_controller->SetVerticalTabsEnabled(true);
  ASSERT_NO_FATAL_FAILURE(ShowRightThread());
  ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());
  tabs_controller->RequestCollapse(true);
  auto* tabs_view = view->vertical_tab_strip_region_view_for_testing();
  ASSERT_TRUE(tabs_view);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return tabs_view->width() == tabs::kVerticalTabStripCollapsedWidth &&
           !tabs_view->IsExpandedOnHover();
  }));

  view->SetFocusToLocationBar(/*is_user_initiated=*/true);
  auto* focus_manager = view->GetFocusManager();
  auto* trigger_focus = focus_manager->GetFocusedView();
  ASSERT_TRUE(trigger_focus);
  const auto before = PageAndThreadBounds();
  const ui::Accelerator escape(ui::VKEY_ESCAPE, ui::EF_NONE);
  ShadowFrameView* shadow = nullptr;
  for (views::View* child : loom()->children()) {
    if (auto* frame = views::AsViewClass<ShadowFrameView>(child)) {
      shadow = frame;
      break;
    }
  }
  ASSERT_TRUE(shadow);
  EXPECT_FALSE(shadow->layer());
  EXPECT_FALSE(tabs_view->shadow_frame()->layer());

  view->OpenLeftLoomPeekForTesting();
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return loom()->width() > LeftLoomCoordinator::kFoldedWidth; }));
  EXPECT_TRUE(shadow->layer());
  EXPECT_EQ(before, PageAndThreadBounds());
  {
    // Requesting a Tabs peek while Loom owns the preview cannot start one.
    auto blocked_peek =
        tabs_view->GetExpandOnHoverLock(ExpandOnHoverLockType::kKeepExpanded);
    EXPECT_FALSE(tabs_view->IsExpandedOnHover());
    EXPECT_EQ(tabs::kVerticalTabStripCollapsedWidth, tabs_view->width());
  }
  loom()->RequestFocus();
  ASSERT_TRUE(loom()->Contains(focus_manager->GetFocusedView()));
  EXPECT_TRUE(focus_manager->ProcessAccelerator(escape));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return loom()->width() == LeftLoomCoordinator::kFoldedWidth; }));
  EXPECT_FALSE(shadow->layer());
  EXPECT_EQ(before, PageAndThreadBounds());
  EXPECT_EQ(trigger_focus, focus_manager->GetFocusedView());

  auto tabs_peek =
      tabs_view->GetExpandOnHoverLock(ExpandOnHoverLockType::kKeepExpanded);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return tabs_view->IsExpandedOnHover() &&
           tabs_view->width() > tabs::kVerticalTabStripCollapsedWidth;
  }));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return tabs_view->shadow_frame()->layer() != nullptr; }));
  EXPECT_EQ(before, PageAndThreadBounds());
  auto* tab_focus = tabs_view->GetDefaultFocusableChild();
  ASSERT_TRUE(tab_focus);
  tab_focus->RequestFocus();
  ASSERT_TRUE(tabs_view->Contains(focus_manager->GetFocusedView()));
  EXPECT_TRUE(focus_manager->ProcessAccelerator(escape));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return !tabs_view->IsExpandedOnHover() &&
           tabs_view->width() == tabs::kVerticalTabStripCollapsedWidth;
  }));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return tabs_view->shadow_frame()->layer() == nullptr; }));
  EXPECT_EQ(before, PageAndThreadBounds());
  EXPECT_EQ(trigger_focus, focus_manager->GetFocusedView());
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       BelowNarrowBudgetBothRailsKeepTheirPeekTargets) {
  gfx::ScopedAnimationDurationScaleMode disable(
      gfx::ScopedAnimationDurationScaleMode::ZERO_DURATION);
  auto* view = browser_view();
  view->GetWidget()->SetBounds(gfx::Rect(10, 10, 913, 850));
  auto* controller = tabs::VerticalTabStripStateController::From(browser());
  ASSERT_TRUE(controller);
  controller->SetVerticalTabsEnabled(true);
  ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());
  auto* tabs_view = view->vertical_tab_strip_region_view_for_testing();
  ASSERT_TRUE(tabs_view);
  ASSERT_LT(view->width(), 914);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return tabs_view->width() == tabs::kVerticalTabStripCollapsedWidth &&
           loom()->width() == LeftLoomCoordinator::kFoldedWidth;
  }));

  const auto page = view->GetContentsView()->GetBoundsInScreen();
  view->OpenLeftLoomPeekForTesting();
  ASSERT_TRUE(base::test::RunUntil([&] {
    return loom()->width() > LeftLoomCoordinator::kFoldedWidth;
  }));
  EXPECT_EQ(page, view->GetContentsView()->GetBoundsInScreen());
  loom()->RequestFocus();
  EXPECT_TRUE(view->GetFocusManager()->ProcessAccelerator(
      ui::Accelerator(ui::VKEY_ESCAPE, ui::EF_NONE)));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return loom()->width() == LeftLoomCoordinator::kFoldedWidth;
  }));

  auto tabs_peek =
      tabs_view->GetExpandOnHoverLock(ExpandOnHoverLockType::kKeepExpanded);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return tabs_view->IsExpandedOnHover() &&
           tabs_view->width() > tabs::kVerticalTabStripCollapsedWidth;
  }));
  EXPECT_EQ(page, view->GetContentsView()->GetBoundsInScreen());
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       WorkDoorsHandsFocusToLeftLoomAndShortcutFoldsIt) {
  gfx::ScopedAnimationDurationScaleMode disable(
      gfx::ScopedAnimationDurationScaleMode::ZERO_DURATION);
  auto* view = browser_view();
  view->GetWidget()->SetBounds(gfx::Rect(10, 10, 1440, 850));
  ASSERT_NO_FATAL_FAILURE(ShowRightThread());
  ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());

  DoorsHost::Show(browser());
  auto* doors = DoorsHost::GetForTesting(browser());
  ASSERT_TRUE(doors);
  auto* contents = doors->web_contents_for_testing();
  ASSERT_TRUE(contents);
  ASSERT_TRUE(content::WaitForLoadStop(contents));
  ASSERT_TRUE(content::ExecJs(contents, "location.assign('#focus-loom');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return !DoorsHost::GetForTesting(browser()) &&
           loom()->width() >= LeftLoomCoordinator::kMinOpenWidth &&
           loom()->Contains(view->GetFocusManager()->GetFocusedView());
  }));
  EXPECT_EQ(SidePanelUI::From(browser())->GetCurrentEntryId(),
            SidePanelEntryId::kMagican);
  EXPECT_NE("/loom", MagicanSidePanelCoordinator::From(browser())
                         ->CommittedPanelUrlForTesting()
                         .path());

  auto* manager = view->GetFocusManager();
  EXPECT_TRUE(manager->ProcessAccelerator(DoorsHost::LoomShortcut()));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return loom()->width() == LeftLoomCoordinator::kFoldedWidth; }));
  EXPECT_FALSE(DoorsHost::GetForTesting(browser()));
  EXPECT_TRUE(manager->ProcessAccelerator(DoorsHost::LoomShortcut()));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return loom()->width() >= LeftLoomCoordinator::kMinOpenWidth &&
           loom()->Contains(manager->GetFocusedView());
  }));
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       NarrowWindowPeeksWithoutRedockingOrFallback) {
  gfx::ScopedAnimationDurationScaleMode disable(
      gfx::ScopedAnimationDurationScaleMode::ZERO_DURATION);
  auto* view = browser_view();
  view->GetWidget()->SetBounds(gfx::Rect(10, 10, 960, 850));
  ASSERT_NO_FATAL_FAILURE(ShowRightThread());
  ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());
  ASSERT_LT(view->width() - view->side_panel()->GetPreferredSize().width(),
            LeftLoomCoordinator::kPreferredPageWidth +
                LeftLoomCoordinator::kMinOpenWidth);
  auto* panel = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(panel);
  const GURL panel_url = panel->CommittedPanelUrlForTesting();
  const auto bounds = PageAndThreadBounds();

  DoorsHost::Show(browser());
  auto* doors = DoorsHost::GetForTesting(browser());
  ASSERT_TRUE(doors);
  auto* contents = doors->web_contents_for_testing();
  ASSERT_TRUE(contents);
  ASSERT_TRUE(content::WaitForLoadStop(contents));
  ASSERT_TRUE(content::ExecJs(contents, "location.assign('#focus-loom');"));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return !DoorsHost::GetForTesting(browser()); }));

  auto* focus_manager = view->GetFocusManager();
  const ui::Accelerator escape(ui::VKEY_ESCAPE, ui::EF_NONE);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return loom()->width() > LeftLoomCoordinator::kFoldedWidth &&
           loom()->Contains(focus_manager->GetFocusedView());
  }));
  EXPECT_EQ(PageAndThreadBounds(), bounds);
  EXPECT_TRUE(focus_manager->ProcessAccelerator(escape));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return loom()->width() == LeftLoomCoordinator::kFoldedWidth; }));

  view->SetFocusToLocationBar(/*is_user_initiated=*/true);
  auto* original_focus = focus_manager->GetFocusedView();
  ASSERT_TRUE(original_focus);
  EXPECT_TRUE(focus_manager->ProcessAccelerator(DoorsHost::LoomShortcut()));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return loom()->width() > LeftLoomCoordinator::kFoldedWidth &&
           loom()->Contains(focus_manager->GetFocusedView());
  }));
  EXPECT_FALSE(DoorsHost::GetForTesting(browser()));
  EXPECT_EQ(panel->CommittedPanelUrlForTesting(), panel_url);
  EXPECT_EQ(PageAndThreadBounds(), bounds);
  EXPECT_TRUE(focus_manager->ProcessAccelerator(escape));
  EXPECT_EQ(focus_manager->GetFocusedView(), original_focus);
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       VibeDevOpensInLoomWindowWithoutReplacingTheRail) {
  ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());
  auto* loom_contents = loom()->web_contents();
  ASSERT_TRUE(loom_contents);
  const GURL source = loom_contents->GetLastCommittedURL();
  auto* tabs = browser()->GetTabStripModel();
  const int count = tabs->count();

  ASSERT_TRUE(content::ExecJs(loom_contents, R"js(
    const studio = document.createElement('a');
    studio.href = '/vibe';
    studio.target = '_blank';
    studio.rel = 'noopener noreferrer';
    document.body.append(studio);
    studio.click();
  )js"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    auto* active = tabs->GetActiveWebContents();
    return tabs->count() == count + 1 && active &&
           active->GetLastCommittedURL().path() == "/vibe";
  }));
  EXPECT_EQ(loom_contents, loom()->web_contents());
  EXPECT_EQ(source, loom_contents->GetLastCommittedURL());
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       ToolbarDoorsFollowsLeftLoomReadiness) {
  gfx::ScopedAnimationDurationScaleMode disable(
      gfx::ScopedAnimationDurationScaleMode::ZERO_DURATION);
  auto* view = browser_view();
  auto* widget = view->GetWidget();
  const gfx::Rect wide(10, 10, 1440, 850);
  widget->SetBounds(wide);
  RunScheduledLayouts();
  auto* doors_button = view->GetLocationBarView()->doors_button_for_testing();
  ASSERT_TRUE(doors_button);
  EXPECT_FALSE(view->IsLeftLoomRailReserved());
  EXPECT_TRUE(doors_button->GetVisible());

  auto* tabs_controller =
      tabs::VerticalTabStripStateController::From(browser());
  ASSERT_TRUE(tabs_controller);
  tabs_controller->SetVerticalTabsEnabled(true);
  tabs_controller->RequestCollapse(true);
  ASSERT_NO_FATAL_FAILURE(ShowRightThread());
  view->side_panel()->SetPanelWidth(720);
  ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());
  ASSERT_TRUE(
      base::test::RunUntil([&] { return !doors_button->GetVisible(); }));

  // The large Thread panel leaves room for the folded rail at the wide size
  // but can consume the rail budget alongside the tabs when the window narrows.
  widget->SetBounds(gfx::Rect(10, 10, 850, 850));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return !view->IsLeftLoomRailReserved() && !doors_button->GetVisible();
  }));
  auto* focus_manager = view->GetFocusManager();
  const auto narrow_bounds = PageAndThreadBounds();
  EXPECT_TRUE(focus_manager->ProcessAccelerator(DoorsHost::LoomShortcut()));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return loom()->GetVisible() &&
           loom()->Contains(focus_manager->GetFocusedView());
  }));
  EXPECT_FALSE(DoorsHost::GetForTesting(browser()));
  EXPECT_FALSE(view->IsLeftLoomRailReserved());
  EXPECT_EQ(narrow_bounds, PageAndThreadBounds());
  EXPECT_TRUE(focus_manager->ProcessAccelerator(
      ui::Accelerator(ui::VKEY_ESCAPE, ui::EF_NONE)));
  ASSERT_TRUE(base::test::RunUntil([&] { return !loom()->GetVisible(); }));

  widget->SetBounds(wide);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return view->IsLeftLoomRailReserved() && !doors_button->GetVisible();
  }));
  // Lite and a disconnected host both report unavailability.
  ASSERT_TRUE(content::ExecJs(loom()->web_contents(),
                              "location.replace('#unavailable');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return !view->IsLeftLoomRailReserved() && doors_button->GetVisible();
  }));

  // A live non-Loom panel keeps custody: the old popup is the fallback rather
  // than navigating that panel and retiring its pending Thread work.
  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  const GURL panel_before = coordinator->CommittedPanelUrlForTesting();
  views::test::ButtonTestApi(doors_button).NotifyDefaultMouseClick();
  auto* doors = DoorsHost::GetForTesting(browser());
  ASSERT_TRUE(doors);
  EXPECT_EQ(coordinator->CommittedPanelUrlForTesting(), panel_before);
  doors->CloseForTesting();
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return !DoorsHost::GetForTesting(browser()); }));
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       ToolbarOpensLoomPanelWithoutExistingPanel) {
  auto* view = browser_view();
  ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());
  ASSERT_TRUE(content::ExecJs(loom()->web_contents(),
                              "location.replace('#unavailable');"));
  ASSERT_TRUE(base::test::RunUntil([&] { return !loom()->GetVisible(); }));
  auto* doors_button = view->GetLocationBarView()->doors_button_for_testing();
  ASSERT_TRUE(doors_button);
  ASSERT_TRUE(doors_button->GetVisible());

  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  views::test::ButtonTestApi(doors_button).NotifyDefaultMouseClick();
  ASSERT_TRUE(base::test::RunUntil([&] {
    return coordinator->CommittedPanelUrlForTesting().path() == "/loom";
  }));
  EXPECT_TRUE(chrome::IsPackagedMagicanUiUrl(
      coordinator->CommittedPanelUrlForTesting()));
  EXPECT_FALSE(DoorsHost::GetForTesting(browser()));
}

IN_PROC_BROWSER_TEST_F(LeftLoomBrowserTest,
                       ShortcutTogglesLoomPanelWithoutLeftLoom) {
  auto* view = browser_view();
  ASSERT_NO_FATAL_FAILURE(SetUpFoldedLoom());
  ASSERT_TRUE(content::ExecJs(loom()->web_contents(),
                              "location.replace('#unavailable');"));
  ASSERT_TRUE(base::test::RunUntil([&] { return !loom()->GetVisible(); }));

  view->SetFocusToLocationBar(/*is_user_initiated=*/true);
  auto* manager = view->GetFocusManager();
  auto* origin_focus = manager->GetFocusedView();
  ASSERT_TRUE(origin_focus);
  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  EXPECT_TRUE(manager->ProcessAccelerator(DoorsHost::LoomShortcut()));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return coordinator->CommittedPanelUrlForTesting().path() == "/loom";
  }));
  EXPECT_TRUE(chrome::IsPackagedMagicanUiUrl(
      coordinator->CommittedPanelUrlForTesting()));
  EXPECT_FALSE(DoorsHost::GetForTesting(browser()));

  EXPECT_TRUE(manager->ProcessAccelerator(DoorsHost::LoomShortcut()));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return !SidePanelUI::From(browser())->IsSidePanelShowing(); }));
  EXPECT_EQ(origin_focus, manager->GetFocusedView());
  EXPECT_FALSE(DoorsHost::GetForTesting(browser()));
}

class DoorsFallbackWithoutCoordinatorBrowserTest : public InProcessBrowserTest {
 public:
  DoorsFallbackWithoutCoordinatorBrowserTest() {
    feature_list_.InitAndDisableFeature(
        chrome::features::kMagicanNativeAutomation);
  }

 private:
  base::test::ScopedFeatureList feature_list_;
};

IN_PROC_BROWSER_TEST_F(DoorsFallbackWithoutCoordinatorBrowserTest,
                       ToolbarKeepsDoorsWhenTheCoordinatorIsUnavailable) {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser());
  ASSERT_TRUE(view);
  auto* button = view->GetLocationBarView()->doors_button_for_testing();
  ASSERT_TRUE(button);
  ASSERT_TRUE(button->GetVisible());
  ASSERT_FALSE(MagicanSidePanelCoordinator::From(browser()));

  views::test::ButtonTestApi(button).NotifyDefaultMouseClick();
  auto* doors = DoorsHost::GetForTesting(browser());
  ASSERT_TRUE(doors);
  doors->CloseForTesting();
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return !DoorsHost::GetForTesting(browser()); }));
}

}  // namespace
}  // namespace magican
