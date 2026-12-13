// Copyright 2019 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/browser_frame_view_mac.h"

#include <AppKit/AppKit.h>

#include "base/functional/callback_helpers.h"
#include "base/run_loop.h"
#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "base/test/bind.h"
#include "build/build_config.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/view_ids.h"
#include "chrome/browser/ui/views/frame/browser_frame_view.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/vertical_tab_strip_region_view.h"
#include "chrome/browser/ui/views/test/vertical_tabs_browser_test_mixin.h"
#include "chrome/browser/ui/views/web_apps/frame_toolbar/web_app_frame_toolbar_view.h"
#include "chrome/browser/ui/views/web_apps/frame_toolbar/web_app_toolbar_button_container.h"
#include "chrome/browser/ui/web_applications/app_browser_controller.h"
#include "chrome/browser/ui/web_applications/test/web_app_browsertest_util.h"
#include "chrome/browser/ui/web_applications/web_app_browsertest_base.h"
#include "chrome/browser/web_applications/test/web_app_install_test_utils.h"
#include "chrome/browser/web_applications/web_app_install_info.h"
#include "chrome/common/pref_names.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/ui_test_utils.h"
#include "components/prefs/pref_service.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "content/public/test/test_navigation_observer.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "ui/base/hit_test.h"
#include "ui/base/test/scoped_fake_nswindow_fullscreen.h"
#include "ui/compositor/layer.h"
#include "ui/compositor/layer_solid_color.h"
#include "ui/events/test/cocoa_test_event_utils.h"
#include "ui/views/controls/label.h"
#include "ui/views/view.h"
#include "ui/views/view_test_api.h"
#include "ui/views/widget/widget.h"
#include "ui/views/window/frame_view.h"
#include "url/gurl.h"

namespace {

class TextChangeWaiter {
 public:
  explicit TextChangeWaiter(views::Label* label)
      : subscription_(label->AddTextChangedCallback(
            base::BindRepeating(&TextChangeWaiter::OnTextChanged,
                                base::Unretained(this)))) {}

  TextChangeWaiter(const TextChangeWaiter&) = delete;
  TextChangeWaiter& operator=(const TextChangeWaiter&) = delete;

  // Runs a loop until a text change is observed (unless one has
  // already been observed, in which case it returns immediately).
  void Wait() {
    if (observed_change_) {
      return;
    }

    run_loop_.Run();
  }

 private:
  void OnTextChanged() {
    observed_change_ = true;
    if (run_loop_.running()) {
      run_loop_.Quit();
    }
  }

  bool observed_change_ = false;
  base::RunLoop run_loop_;
  base::CallbackListSubscription subscription_;
};

}  // anonymous namespace

using WorkspaceFrameBrowserTest = InProcessBrowserTest;

IN_PROC_BROWSER_TEST_F(WorkspaceFrameBrowserTest,
                       SharedProfileWindowsKeepIndependentWorkspaceLines) {
  ui::test::ScopedFakeNSWindowFullscreen fake_fullscreen;
  auto* profile = browser()->GetProfile();
  BrowserWindowCreateParams personal(*profile, /*from_user_gesture=*/false);
  personal.should_trigger_session_restore = false;
  personal.magican_workspace =
      BrowserWindowCreateParams::MagicanWorkspaceBinding{
          .principal = "owner",
          .workspace_id = "personal",
          .sign_in_set_id = "shared",
          .color_rgb = 0xe2655a,
          .generation = "2026-12-12T11:00:00Z",
      };
  auto project = personal.Clone();
  project.magican_workspace->workspace_id = "side-project";
  project.magican_workspace->color_rgb = 0x2b6cb0;
  auto* personal_window = CreateBrowserWindow(std::move(personal));
  auto* project_window = CreateBrowserWindow(std::move(project));
  ASSERT_TRUE(personal_window);
  ASSERT_TRUE(project_window);
  EXPECT_EQ(personal_window->GetProfile(), project_window->GetProfile());
  EXPECT_EQ("personal", BrowserInitState::From(personal_window)
                            ->magican_workspace_restore_hint());
  EXPECT_EQ(
      "side-project",
      BrowserInitState::From(project_window)->magican_workspace_restore_hint());

  auto frame_for = [](BrowserWindowInterface* window) {
    auto* widget = BrowserView::GetBrowserViewForBrowser(window)->GetWidget();
    widget->LayoutRootViewIfNecessary();
    return static_cast<BrowserFrameViewMac*>(
        widget->non_client_view()->frame_view());
  };
  auto* personal_frame = frame_for(personal_window);
  auto* project_frame = frame_for(project_window);
  auto* personal_line = personal_frame->workspace_line_.view();
  auto* project_line = project_frame->workspace_line_.view();
  ASSERT_TRUE(personal_line);
  ASSERT_TRUE(project_line);
  EXPECT_EQ(
      0xffe2655au,
      personal_line->layer()->AsSolidColor()->background_color().toSkColor());
  EXPECT_EQ(
      0xff2b6cb0u,
      project_line->layer()->AsSolidColor()->background_color().toSkColor());
  EXPECT_EQ(2, personal_line->height());

  profile->GetPrefs()->SetBoolean(prefs::kShowFullscreenToolbar, true);
  chrome::ToggleFullscreenMode(personal_window);
  ASSERT_TRUE(
      BrowserView::GetBrowserViewForBrowser(personal_window)->IsFullscreen());
  frame_for(personal_window);
  EXPECT_TRUE(personal_line->GetVisible());
  chrome::ToggleFullscreenMode(personal_window);
  EXPECT_EQ(personal_frame, personal_line->parent());
  EXPECT_TRUE(personal_line->GetVisible());

  BrowserWindowCreateParams restore(*profile, /*from_user_gesture=*/false);
  restore.should_trigger_session_restore = false;
  restore.creation_source =
      BrowserWindowCreateParams::CreationSource::kSessionRestore;
  restore.magican_workspace_restore_hint = "side-project";
  auto* restored = CreateBrowserWindow(std::move(restore));
  ASSERT_TRUE(restored);
  EXPECT_FALSE(BrowserInitState::From(restored)->magican_workspace());
  EXPECT_FALSE(
      BrowserInitState::From(restored)->magican_workspace_restore_identity());
  EXPECT_EQ("side-project",
            BrowserInitState::From(restored)->magican_workspace_restore_hint());
  EXPECT_FALSE(frame_for(restored)->workspace_line_.view());
}

IN_PROC_BROWSER_TEST_F(WorkspaceFrameBrowserTest,
                       WorkspaceRestoreReferenceNeedsFreshAuthority) {
  auto* profile = browser()->GetProfile();
  BrowserWindowCreateParams restore(*profile, /*from_user_gesture=*/false);
  restore.should_trigger_session_restore = false;
  restore.creation_source =
      BrowserWindowCreateParams::CreationSource::kSessionRestore;
  restore.magican_workspace_restore_hint = "side-project";
  restore.magican_workspace_restore_reference =
      R"({"principal":"owner","workspace":"side-project","sign_in_set":"shared","generation":"2026-12-12T11:00:00Z"})";
  auto mismatched = restore.Clone();
  mismatched.magican_workspace_restore_hint = "other-project";

  auto* window = CreateBrowserWindow(std::move(restore));
  ASSERT_TRUE(window);
  auto* init = BrowserInitState::From(window);
  auto identity = init->magican_workspace_restore_identity();
  ASSERT_TRUE(identity);
  EXPECT_EQ("owner", identity->principal);
  EXPECT_EQ("side-project", identity->workspace_id);
  EXPECT_EQ("shared", identity->sign_in_set_id);
  EXPECT_EQ("2026-12-12T11:00:00Z", identity->generation);
  EXPECT_FALSE(init->magican_workspace());
  EXPECT_TRUE(init->magican_workspace_session_key().is_empty());

  const BrowserWindowCreateParams::MagicanWorkspaceBinding stale{
      .principal = identity->principal,
      .workspace_id = identity->workspace_id,
      .sign_in_set_id = identity->sign_in_set_id,
      .color_rgb = 0xe2655a,
      .generation = "2026-12-12T12:00:00Z",
  };
  EXPECT_FALSE(init->AdoptRestoredMagicanWorkspace(
      stale, base::UnguessableToken::Create()));
  EXPECT_FALSE(init->magican_workspace());
  EXPECT_TRUE(init->magican_workspace_session_key().is_empty());

  auto* mismatched_window = CreateBrowserWindow(std::move(mismatched));
  ASSERT_TRUE(mismatched_window);
  EXPECT_FALSE(BrowserInitState::From(mismatched_window)
                   ->magican_workspace_restore_identity());
  EXPECT_EQ("other-project", BrowserInitState::From(mismatched_window)
                                 ->magican_workspace_restore_hint());
}

enum class PrefixTitles { kEnabled, kDisabled };

using BrowserFrameViewMacBrowserTestTitlePrefixed =
    web_app::WebAppBrowserTestBase;

// This will always be flaky on mac due to RemoteCocoa, the way it mocks out
// fullscreen doesn't play with remote cocoa. So it gets true fullscreen (which
// would probably be flaky in browser tests), but then also hits the DCHECK
// because it tests real full screen. https://crbug.com/333417404
#if BUILDFLAG(IS_MAC)
#define MAYBE_TitleUpdates DISABLED_TitleUpdates
#else
#define MAYBE_TitleUpdates TitleUpdates
#endif
IN_PROC_BROWSER_TEST_F(BrowserFrameViewMacBrowserTestTitlePrefixed,
                       MAYBE_TitleUpdates) {
  ui::test::ScopedFakeNSWindowFullscreen fake_fullscreen;

  const GURL start_url = GetInstallableAppURL();
  const webapps::AppId app_id = InstallPWA(start_url);
  BrowserWindowInterface* const browser = LaunchWebAppBrowser(app_id);
  content::WebContents* const web_contents =
      browser->GetTabStripModel()->GetActiveWebContents();
  // Ensure the main page has loaded and is ready for ExecJs DOM manipulation.
  ASSERT_TRUE(content::NavigateToURL(web_contents, start_url));

  BrowserView* const browser_view =
      BrowserView::GetBrowserViewForBrowser(browser);
  views::FrameView* const frame_view =
      browser_view->GetWidget()->non_client_view()->frame_view();
  auto* const title =
      static_cast<views::Label*>(frame_view->GetViewByID(VIEW_ID_WINDOW_TITLE));

  {
    chrome::ToggleFullscreenMode(browser);
    EXPECT_TRUE(browser_view->GetWidget()->IsFullscreen());
    TextChangeWaiter waiter(title);
    ASSERT_TRUE(content::ExecJs(
        web_contents,
        "document.querySelector('title').textContent = 'Full Screen'"));
    waiter.Wait();
    EXPECT_EQ(u"A Web App - Full Screen", title->GetText());
  }

  {
    chrome::ToggleFullscreenMode(browser);
    EXPECT_FALSE(browser_view->GetWidget()->IsFullscreen());
    TextChangeWaiter waiter(title);
    ASSERT_TRUE(content::ExecJs(
        web_contents,
        "document.querySelector('title').textContent = 'Not Full Screen'"));
    waiter.Wait();
    EXPECT_EQ(u"A Web App - Not Full Screen", title->GetText());
  }
}

using BrowserFrameViewMacBrowserTest = web_app::WebAppBrowserTestBase;

// Test to make sure the WebAppToolbarFrame triggers an InvalidateLayout() when
// toggled in fullscreen mode.
// TODO(crbug.com/40735737): Flaky on Mac.
#if BUILDFLAG(IS_MAC)
#define MAYBE_ToolbarLayoutFullscreenTransition \
  DISABLED_ToolbarLayoutFullscreenTransition
#else
#define MAYBE_ToolbarLayoutFullscreenTransition \
  ToolbarLayoutFullscreenTransition
#endif
IN_PROC_BROWSER_TEST_F(BrowserFrameViewMacBrowserTest,
                       MAYBE_ToolbarLayoutFullscreenTransition) {
  ui::test::ScopedFakeNSWindowFullscreen fake_fullscreen;

  const GURL start_url = GetInstallableAppURL();
  const webapps::AppId app_id = InstallPWA(start_url);
  BrowserWindowInterface* const browser = LaunchWebAppBrowser(app_id);

  BrowserView* browser_view = BrowserView::GetBrowserViewForBrowser(browser);
  BrowserFrameView* const frame_view = static_cast<BrowserFrameView*>(
      browser_view->GetWidget()->non_client_view()->frame_view());

  // Trigger a layout on the view tree to address any invalid layouts waiting
  // for a re-layout.
  views::ViewTestApi frame_view_test_api(frame_view);
  browser_view->GetWidget()->LayoutRootViewIfNecessary();

  // Assert that the layout of the frame view is in a valid state.
  EXPECT_FALSE(frame_view_test_api.needs_layout());

  PrefService* prefs = browser->GetProfile()->GetPrefs();
  prefs->SetBoolean(prefs::kShowFullscreenToolbar, false);

  chrome::ToggleFullscreenMode(browser);
  EXPECT_FALSE(frame_view_test_api.needs_layout());

  prefs->SetBoolean(prefs::kShowFullscreenToolbar, true);

  // Showing the toolbar in fullscreen mode should trigger a layout
  // invalidation.
  EXPECT_TRUE(frame_view_test_api.needs_layout());
}

class VerticalTabStripDoubleClickMacTest
    : public VerticalTabsBrowserTestMixin<InProcessBrowserTest> {};

// Test that double-clicking on the empty area of the vertical tab strip
// zooms the window according to the macOS system preference.
IN_PROC_BROWSER_TEST_F(VerticalTabStripDoubleClickMacTest,
                       DoubleClickOnEmptyAreaZoomsWindow) {
  VerticalTabStripRegionView* view =
      BrowserView::GetBrowserViewForBrowser(browser())
          ->vertical_tab_strip_region_view_for_testing();
  ASSERT_TRUE(view);
  ASSERT_TRUE(view->GetVisible());

  // Pick a point in the empty space below all tabs. The vertical center of
  // the bottom half of the region view should be well below the last tab.
  const gfx::Rect bounds = view->GetLocalBounds();
  gfx::Point caption_point = bounds.bottom_center();
  caption_point.Offset(0, -bounds.height() / 4);
  ASSERT_TRUE(view->IsPositionInWindowCaption(caption_point));

  // Convert to widget (window) coordinates.
  views::View::ConvertPointToWidget(view, &caption_point);

  // Override the system preference for the test and ensure it's restored.
  NSString* const kPrefKey = @"AppleActionOnDoubleClick";
  NSString* original_action =
      [[NSUserDefaults standardUserDefaults] stringForKey:kPrefKey];
  [[NSUserDefaults standardUserDefaults] setObject:@"Maximize" forKey:kPrefKey];
  // Should be restored at the end of the test, even if it fails.
  base::ScopedClosureRunner restore_pref(base::BindOnce(^{
    if (original_action) {
      [[NSUserDefaults standardUserDefaults] setObject:original_action
                                                forKey:kPrefKey];
    } else {
      [[NSUserDefaults standardUserDefaults] removeObjectForKey:kPrefKey];
    }
  }));

  NSWindow* ns_window =
      browser()->GetWindow()->GetNativeWindow().GetNativeNSWindow();
  ASSERT_TRUE(ns_window);

  // Widget coordinates use top-left origin; NSWindow coordinates use
  // bottom-left origin. Since Chromium uses NSFullSizeContentViewWindowMask,
  // the content view fills the entire window frame.
  NSPoint ns_point =
      NSMakePoint(caption_point.x(),
                  NSHeight([ns_window.contentView frame]) - caption_point.y());

  EXPECT_FALSE([ns_window isZoomed]);

  // Send a double-click (mouseDown + mouseUp with clickCount=2) via
  // cocoa_test_event_utils.
  [ns_window sendEvent:cocoa_test_event_utils::MouseEventAtPointInWindow(
                           ns_point, NSEventTypeLeftMouseDown, ns_window, 2)];
  [ns_window sendEvent:cocoa_test_event_utils::MouseEventAtPointInWindow(
                           ns_point, NSEventTypeLeftMouseUp, ns_window, 2)];

  EXPECT_TRUE([ns_window isZoomed]);
}
