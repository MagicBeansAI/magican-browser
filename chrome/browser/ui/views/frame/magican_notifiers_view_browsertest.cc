// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/magican_notifiers_view.h"

#include <array>
#include <memory>
#include <vector>

#include "base/test/bind.h"
#include "base/test/run_until.h"
#include "base/test/scoped_feature_list.h"
#include "build/build_config.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/common/magican/notifiers.mojom.h"
#include "chrome/common/magican_features.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/ui_test_utils.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "ui/base/window_open_disposition.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

using MagicanNotifiersViewBrowserTest = InProcessBrowserTest;

IN_PROC_BROWSER_TEST_F(MagicanNotifiersViewBrowserTest,
                       ClipToPageAndRejectOtherDocuments) {
  magican::MagicanNotifiersView overlay(
      browser()->GetProfile(), /*profile_publishers_allowed=*/false);
  overlay.SetPageArea(gfx::Rect(210, 90, 650, 640), 800,
                      /*presentation=*/false);
  EXPECT_EQ(gfx::Rect(210, 100, 650, 616), overlay.bounds());
  EXPECT_FALSE(overlay.GetVisible());
  EXPECT_FALSE(overlay.HitTestPoint(gfx::Point(500, 40)));

  auto* page = browser()->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(page);
  auto* frame = page->GetPrimaryMainFrame();
  ASSERT_TRUE(frame);
  ASSERT_FALSE(overlay.CanBind(*frame));
  const std::array regions = {gfx::Rect(400, 0, 250, 40)};
  EXPECT_FALSE(overlay.SetHitRegions(*frame, overlay.revision(), regions));

  const uint32_t initial_revision = overlay.revision();
  EXPECT_FALSE(overlay.GetGeometry()->profile_publishers_allowed);
  EXPECT_FALSE(overlay.GetGeometry()->ear_listening);
  overlay.SetEarListening(true);
  EXPECT_TRUE(overlay.GetGeometry()->ear_listening);
  EXPECT_EQ(initial_revision, overlay.revision());
  overlay.SetEarListening(false);
  EXPECT_FALSE(overlay.GetGeometry()->ear_listening);
  EXPECT_EQ(overlay.GetGeometry()->capture_state,
            magican::mojom::NotifiersCaptureState::kStopped);
  overlay.SetEarCaptureState(magican::mojom::NotifiersCaptureState::kPaused);
  EXPECT_EQ(overlay.GetGeometry()->capture_state,
            magican::mojom::NotifiersCaptureState::kPaused);
  EXPECT_EQ(initial_revision, overlay.revision());
  overlay.SetEarCaptureState(magican::mojom::NotifiersCaptureState::kStopped);
  overlay.SetPageArea(gfx::Rect(210, 90, 650, 200), 800,
                      /*presentation=*/false);
  EXPECT_EQ(gfx::Rect(210, 100, 650, 190), overlay.bounds());
  EXPECT_NE(initial_revision, overlay.revision());

  const uint32_t revision_before_presentation = overlay.revision();
  overlay.SetPageArea(gfx::Rect(210, 90, 650, 200), 800,
                      /*presentation=*/true);
  EXPECT_NE(revision_before_presentation, overlay.revision());
  EXPECT_FALSE(overlay.GetVisible());
}

IN_PROC_BROWSER_TEST_F(MagicanNotifiersViewBrowserTest,
                       StartupConnectingPausesProfilePublishers) {
  magican::MagicanNotifiersView personal(
      browser()->GetProfile(), /*profile_publishers_allowed=*/true);
  personal.SetEarListening(true);
  EXPECT_TRUE(personal.GetGeometry()->profile_publishers_allowed);
  EXPECT_FALSE(personal.GetGeometry()->startup_peer_expected);
  personal.SetStartupPeerExpected(true);
  EXPECT_TRUE(personal.GetGeometry()->startup_peer_expected);
  EXPECT_TRUE(personal.GetGeometry()->profile_publishers_allowed);
  const uint32_t ready_revision = personal.revision();

  personal.SetStartupPublishersSuspended(true);
  EXPECT_FALSE(personal.GetGeometry()->profile_publishers_allowed);
  EXPECT_TRUE(personal.GetGeometry()->ear_listening);
  EXPECT_NE(ready_revision, personal.revision());
  const uint32_t connecting_revision = personal.revision();
  personal.SetStartupPublishersSuspended(true);
  EXPECT_EQ(connecting_revision, personal.revision());

  personal.SetStartupPublishersSuspended(false);
  EXPECT_TRUE(personal.GetGeometry()->profile_publishers_allowed);
  EXPECT_NE(connecting_revision, personal.revision());

  magican::MagicanNotifiersView workspace(
      browser()->GetProfile(), /*profile_publishers_allowed=*/false);
  workspace.SetStartupPublishersSuspended(true);
  workspace.SetStartupPublishersSuspended(false);
  EXPECT_FALSE(workspace.GetGeometry()->profile_publishers_allowed);
}

IN_PROC_BROWSER_TEST_F(MagicanNotifiersViewBrowserTest,
                       PublishedRunIdRespectsOverlayAdmission) {
  magican::MagicanNotifiersView overlay(
      browser()->GetProfile(), /*profile_publishers_allowed=*/true);
  overlay.SetPageArea(gfx::Rect(0, 60, 400, 280), 500,
                      /*presentation=*/false);
  const auto revision = overlay.revision();
  overlay.SetDisplayedRunId("run-123");
  EXPECT_EQ(overlay.GetGeometry()->current_run_id, "run-123");
  EXPECT_EQ(overlay.revision(), revision);
  overlay.SetStartupPublishersSuspended(true);
  EXPECT_FALSE(overlay.GetGeometry()->current_run_id);
  overlay.SetStartupPublishersSuspended(false);
  EXPECT_FALSE(overlay.GetGeometry()->current_run_id);
  overlay.SetDisplayedRunId("run-123");
  overlay.SetPageArea(gfx::Rect(0, 60, 400, 280), 500,
                      /*presentation=*/true);
  EXPECT_FALSE(overlay.GetGeometry()->current_run_id);
  overlay.SetPageArea(gfx::Rect(0, 60, 400, 280), 500,
                      /*presentation=*/false);
  overlay.SetDisplayedRunId("");
  EXPECT_FALSE(overlay.GetGeometry()->current_run_id);
}

#if defined(MAGICAN_HAS_PACKAGED_UI_TEST_ASSETS)
namespace magican {

class MagicanNotifiersViewTestApi {
 public:
  static void Click(MagicanNotifiersView& view, const gfx::Point& point) {
    view.OnMousePressAt(point);
  }

  static void DeliverThisPageCommand(MagicanNotifiersView& view,
                                     int anchor_x,
                                     uint32_t revision) {
    view.command_observers_.Notify(mojom::NotifiersCommand::kOpenThisPage,
                                   anchor_x, revision, std::string());
  }
};

}  // namespace magican

class MagicanNotifiersPackagedBrowserTest : public InProcessBrowserTest {
 public:
  MagicanNotifiersPackagedBrowserTest() {
    features_.InitAndEnableFeature(chrome::features::kMagicanNotifiers);
  }

 private:
  base::test::ScopedFeatureList features_;
};

IN_PROC_BROWSER_TEST_F(MagicanNotifiersPackagedBrowserTest,
                       RunsAttentionRequiresCurrentNotifierRevision) {
  auto* browser_view = BrowserView::GetBrowserViewForBrowser(browser());
  std::vector<bool> attention;
  auto& overlay = *browser_view->AddChildView(
      std::make_unique<magican::MagicanNotifiersView>(
          browser()->GetProfile(), /*profile_publishers_allowed=*/true));
  overlay.SetPageArea(gfx::Rect(0, 70, 640, 480), 650,
                      /*presentation=*/false);
  overlay.Load(browser());
  auto* contents = overlay.GetWebContents();
  ASSERT_TRUE(content::WaitForLoadStop(contents));
  auto* frame = contents->GetPrimaryMainFrame();
  ASSERT_TRUE(frame);
  ASSERT_TRUE(overlay.CanBind(*frame));
#if BUILDFLAG(IS_MAC)
  EXPECT_EQ("true,false,false,undefined", content::EvalJs(frame, R"(
    new Promise(resolve => {
      function read() {
        const host = window.magicanHost;
        if (!host?.workspaceIdentity) return;
        removeEventListener('magicanhostready', read);
        host.workspaceIdentity().then(reply =>
          resolve([reply.ok, reply.required, reply.bound,
                   typeof host.workspaceFetch].join(',')));
      }
      addEventListener('magicanhostready', read);
      read();
    });
  )"));
#endif
  auto* ordinary_tab = browser()->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(ordinary_tab);
  ASSERT_TRUE(ordinary_tab->GetPrimaryMainFrame());
  overlay.SetRunsAttentionCallback(base::BindLambdaForTesting(
      [&attention](bool active,
                   const magican::startup::WorkspaceWindowSession* session) {
        EXPECT_FALSE(session);
        attention.push_back(active);
      }));

  const auto revision = overlay.revision();
  EXPECT_FALSE(overlay.SetRunsAttention(*ordinary_tab->GetPrimaryMainFrame(),
                                        revision, true));
  EXPECT_TRUE(overlay.SetRunsAttention(*frame, revision, true));
  EXPECT_EQ(attention, std::vector<bool>({true}));

  overlay.SetStartupPublishersSuspended(true);
  EXPECT_EQ(attention, std::vector<bool>({true, false}));
  EXPECT_FALSE(overlay.SetRunsAttention(*frame, overlay.revision(), true));

  overlay.SetStartupPublishersSuspended(false);
  EXPECT_FALSE(overlay.SetRunsAttention(*frame, revision, true));
  EXPECT_EQ(attention, std::vector<bool>({true, false, false}));

  overlay.SetRunsAttentionCallback({});
}

IN_PROC_BROWSER_TEST_F(MagicanNotifiersPackagedBrowserTest,
                       WorkspaceRunsAttentionRequiresSnapshot) {
  auto* browser_view = BrowserView::GetBrowserViewForBrowser(browser());
  std::vector<bool> attention;
  auto& overlay = *browser_view->AddChildView(
      std::make_unique<magican::MagicanNotifiersView>(
          browser()->GetProfile(), /*profile_publishers_allowed=*/false));
  overlay.SetPageArea(gfx::Rect(0, 70, 640, 480), 650,
                      /*presentation=*/false);
  overlay.Load();
  auto* contents = overlay.GetWebContents();
  ASSERT_TRUE(content::WaitForLoadStop(contents));
  overlay.SetRunsAttentionCallback(base::BindLambdaForTesting(
      [&attention](bool active,
                   const magican::startup::WorkspaceWindowSession* session) {
        EXPECT_FALSE(session);
        attention.push_back(active);
      }));
  const auto revision = overlay.revision();

  EXPECT_EQ(true,
            content::EvalJs(contents,
                            content::JsReplace(R"js(
    (async () => {
      magican.notifiers.setRunsAttention($1, true);
      const runs = await magican.notifiers.readWorkspaceRuns($1);
      const question = await magican.notifiers.readWorkspaceRunsQuestion(
          $1, 'pending:unknown');
      return runs === null && question === null;
    })()
  )js",
                                               static_cast<double>(revision))));
  EXPECT_TRUE(attention.empty());
  overlay.SetRunsAttentionCallback({});
}

IN_PROC_BROWSER_TEST_F(MagicanNotifiersPackagedBrowserTest,
                       ReportsRegionsFromPackagedFrame) {
  auto* browser_view = BrowserView::GetBrowserViewForBrowser(browser());
  auto& overlay = *browser_view->AddChildView(
      std::make_unique<magican::MagicanNotifiersView>(
          browser()->GetProfile(), /*profile_publishers_allowed=*/true));
  overlay.SetPageArea(gfx::Rect(0, 70, 640, 480), 650,
                      /*presentation=*/false);
  overlay.Load();
  auto* contents = overlay.GetWebContents();
  ASSERT_TRUE(content::WaitForLoadStop(contents));
  ASSERT_TRUE(overlay.CanBind(*contents->GetPrimaryMainFrame()));
  EXPECT_TRUE(overlay.GetGeometry()->profile_publishers_allowed);
  EXPECT_EQ(true, content::EvalJs(contents, R"js(
      (async () => {
        if (!window.magican?.notifiers) {
          await new Promise(resolve => {
            window.addEventListener('magican-notifiers-ready', resolve, {once: true});
            setTimeout(resolve, 3000);
          });
        }
        if (!window.magican?.notifiers) return false;
        window.notifiersCommand = new Promise(resolve => {
          window.resolveNotifiersCommand = resolve;
        });
        window.magican.notifiers.subscribe(state => {
          if (state.type === 'command') {
            window.resolveNotifiersCommand(state.command === 'openRunsItem'
              ? state.pendingItemId + ':' + state.revision
              : state.command === 'openEar' || state.command === 'openRuns' ||
                  state.command === 'openThisPage'
                ? state.command + ':' + state.anchorX + ':' + state.revision
                : state.command + ':' + state.anchorX);
            return;
          }
          window.magican.notifiers.setHitRegions(state.revision, [
            {x: 500, y: 0, width: 36, height: 36},
            {x: 550, y: 0, width: 36, height: 36},
          ]);
        });
        return true;
      })()
    )js", content::EXECUTE_SCRIPT_NO_USER_GESTURE));
  ASSERT_TRUE(base::test::RunUntil([&] { return overlay.GetVisible(); }));
  EXPECT_TRUE(overlay.HitTestPoint(gfx::Point(510, 10)));
  EXPECT_FALSE(overlay.HitTestPoint(gfx::Point(540, 10)));
  EXPECT_TRUE(overlay.HitTestPoint(gfx::Point(560, 10)));

  // A delayed Glance command from a previous page cannot win over the
  // current revision; both messages pass through the real renderer binding.
  ASSERT_GT(overlay.revision(), 0u);
  magican::MagicanNotifiersViewTestApi::DeliverThisPageCommand(
      overlay, 590, overlay.revision() - 1);
  ASSERT_TRUE(overlay.SendCommand(
      magican::mojom::NotifiersCommand::kOpenThisPage, 600));
  EXPECT_EQ("openThisPage:600:" + std::to_string(overlay.revision()),
            content::EvalJs(contents, "window.notifiersCommand",
                            content::EXECUTE_SCRIPT_NO_USER_GESTURE));

  using Command = magican::mojom::NotifiersCommand;
  ASSERT_TRUE(content::ExecJs(contents, R"js(
    window.notifiersCommand = new Promise(resolve => {
      window.resolveNotifiersCommand = resolve;
    });
  )js", content::EXECUTE_SCRIPT_NO_USER_GESTURE));
  ASSERT_TRUE(overlay.SendCommand(Command::kOpenEar, 480));
  EXPECT_EQ("openEar:480:" + std::to_string(overlay.revision()),
            content::EvalJs(contents, "window.notifiersCommand",
                            content::EXECUTE_SCRIPT_NO_USER_GESTURE));

  ASSERT_TRUE(content::ExecJs(contents, R"js(
    window.notifiersCommand = new Promise(resolve => {
      window.resolveNotifiersCommand = resolve;
    });
  )js", content::EXECUTE_SCRIPT_NO_USER_GESTURE));
  ASSERT_TRUE(overlay.SendCommand(Command::kOpenRuns, 320));
  EXPECT_EQ("openRuns:320:" + std::to_string(overlay.revision()),
            content::EvalJs(contents, "window.notifiersCommand",
                            content::EXECUTE_SCRIPT_NO_USER_GESTURE));

  EXPECT_FALSE(overlay.SendCommand(Command::kOpenRunsItem, 0, "invalid/id"));
  ASSERT_TRUE(content::ExecJs(contents, R"js(
    window.notifiersCommand = new Promise(resolve => {
      window.resolveNotifiersCommand = resolve;
    });
  )js", content::EXECUTE_SCRIPT_NO_USER_GESTURE));
  ASSERT_TRUE(overlay.SendCommand(Command::kOpenRunsItem, 0, "request:exact"));
  EXPECT_EQ("request:exact:" + std::to_string(overlay.revision()),
            content::EvalJs(contents, "window.notifiersCommand",
                            content::EXECUTE_SCRIPT_NO_USER_GESTURE));

  std::vector<Command> commands;
  auto subscription = overlay.ObserveCommands(base::BindLambdaForTesting(
      [&](Command command, int, uint32_t, const std::string&) {
        commands.push_back(command);
      }));
  magican::MagicanNotifiersViewTestApi::Click(overlay, gfx::Point(510, 10));
  EXPECT_TRUE(commands.empty());
  magican::MagicanNotifiersViewTestApi::Click(overlay, gfx::Point(540, 10));
  EXPECT_EQ((std::vector{Command::kDismiss}), commands);

  int page_info_opens = 0;
  overlay.SetOpenPageInfoCallback(base::BindLambdaForTesting([&] {
    ++page_info_opens;
    return true;
  }));
  const uint32_t stale = overlay.revision();
  overlay.InvalidatePage();
  ASSERT_TRUE(base::test::RunUntil([&] { return overlay.GetVisible(); }));
  using Loudness = magican::mojom::NotifiersEarLoudness;
  std::vector<Loudness> selected_loudness;
  int pauses = 0;
  overlay.SetEarControls(
      base::BindLambdaForTesting(
          [&](Loudness choice) { selected_loudness.push_back(choice); }),
      base::BindLambdaForTesting([&] { ++pauses; }));
  overlay.SetEarListening(true, Loudness::kGraded);
  auto& notifiers_frame = *contents->GetPrimaryMainFrame();
  ASSERT_FALSE(notifiers_frame.HasTransientUserActivation());
  overlay.SetEarLoudness(notifiers_frame, overlay.revision(), Loudness::kQuiet);
  overlay.PauseEar(notifiers_frame, overlay.revision());
  EXPECT_TRUE(selected_loudness.empty());
  EXPECT_EQ(0, pauses);

  ASSERT_TRUE(content::ExecJs(contents, "true"));
  ASSERT_TRUE(notifiers_frame.HasTransientUserActivation());
  overlay.SetEarLoudness(notifiers_frame, stale, Loudness::kQuiet);
  overlay.PauseEar(notifiers_frame, stale);
  overlay.SetEarLoudness(notifiers_frame, overlay.revision(), Loudness::kBold);
  EXPECT_FALSE(notifiers_frame.HasTransientUserActivation());
  overlay.PauseEar(notifiers_frame, overlay.revision());
  EXPECT_EQ((std::vector{Loudness::kBold}), selected_loudness);
  EXPECT_EQ(0, pauses);

  ASSERT_TRUE(content::ExecJs(contents, "true"));
  overlay.PauseEar(notifiers_frame, overlay.revision());
  EXPECT_EQ(1, pauses);
  overlay.SetEarListening(false);
  ASSERT_TRUE(content::ExecJs(contents, "true"));
  overlay.PauseEar(notifiers_frame, overlay.revision());
  EXPECT_EQ(1, pauses);

  int listens = 0;
  overlay.SetListenToTabCallback(base::BindLambdaForTesting([&] { ++listens; }));
  EXPECT_FALSE(notifiers_frame.HasTransientUserActivation());
  overlay.ListenToTab(notifiers_frame, overlay.revision());
  EXPECT_EQ(0, listens);
  ASSERT_TRUE(content::ExecJs(contents, "true"));
  overlay.ListenToTab(notifiers_frame, stale);
  EXPECT_EQ(0, listens);
  ASSERT_TRUE(content::ExecJs(contents, "true"));
  overlay.ListenToTab(notifiers_frame, overlay.revision());
  EXPECT_EQ(1, listens);
  overlay.SetPageArea(gfx::Rect(0, 70, 640, 480), 650, /*presentation=*/true);
  ASSERT_TRUE(content::ExecJs(contents, "true"));
  overlay.ListenToTab(notifiers_frame, overlay.revision());
  EXPECT_EQ(1, listens);

  overlay.OpenPageInfo(stale);
  EXPECT_EQ(0, page_info_opens);
  overlay.OpenPageInfo(overlay.revision());
  EXPECT_EQ(1, page_info_opens);
  EXPECT_EQ((std::vector{Command::kDismiss, Command::kDismiss}), commands);

  overlay.SetPageArea(gfx::Rect(0, 70, 640, 480), 650, /*presentation=*/true);
  EXPECT_EQ(
      (std::vector{Command::kDismiss, Command::kDismiss, Command::kDismiss}),
      commands);
  overlay.OpenPageInfo(overlay.revision());
  EXPECT_EQ(1, page_info_opens);
  EXPECT_TRUE(overlay.GetGeometry()->presentation);
  EXPECT_FALSE(overlay.SendCommand(Command::kOpenUrgent));
  EXPECT_FALSE(overlay.GetVisible());
}
IN_PROC_BROWSER_TEST_F(MagicanNotifiersPackagedBrowserTest,
                       AppDestinationRequiresCurrentGestureAndAllowedRoute) {
  auto* browser_view = BrowserView::GetBrowserViewForBrowser(browser());
  auto& overlay = *browser_view->AddChildView(
      std::make_unique<magican::MagicanNotifiersView>(
          browser()->GetProfile(), /*profile_publishers_allowed=*/true));
  overlay.SetPageArea(gfx::Rect(0, 70, 640, 480), 650, /*presentation=*/false);
  overlay.Load();
  auto* contents = overlay.GetWebContents();
  ASSERT_TRUE(content::WaitForLoadStop(contents));
  ASSERT_EQ(true, content::EvalJs(contents, R"js(
      (async () => {
        if (!window.magican?.notifiers) {
          await new Promise(resolve => {
            window.addEventListener('magican-notifiers-ready', resolve, {once: true});
            setTimeout(resolve, 3000);
          });
        }
        if (!window.magican?.notifiers) return false;
        magican.notifiers.subscribe(state => {
          if (state.type === 'geometry') {
            window.appPathRevision = state.revision;
            magican.notifiers.setHitRegions(state.revision, [
              {x: 500, y: 0, width: 36, height: 36},
            ]);
          }
        });
        return true;
      })()
    )js", content::EXECUTE_SCRIPT_NO_USER_GESTURE));
  ASSERT_TRUE(base::test::RunUntil([&] { return overlay.GetVisible(); }));

  std::vector<GURL> destinations;
  overlay.SetOpenAppPathCallback(base::BindLambdaForTesting(
      [&](const GURL& url) {
        destinations.push_back(url);
        return true;
      }));
  ASSERT_TRUE(content::ExecJs(
      contents, "magican.notifiers.openAppPath(appPathRevision, '/feed')",
      content::EXECUTE_SCRIPT_NO_USER_GESTURE));
  ASSERT_TRUE(content::ExecJs(contents, R"js(
    magican.notifiers.openAppPath(appPathRevision + 1, '/feed');
    magican.notifiers.openAppPath(appPathRevision, '/settings');
    magican.notifiers.openAppPath(appPathRevision, '/live-work/other');
    magican.notifiers.openAppPath(appPathRevision, '/lessons');
    magican.notifiers.openAppPath(appPathRevision, '/lessons?play=..');
    magican.notifiers.openAppPath(appPathRevision, '/lessons?play=pkg-one&here=pkg-other');
    magican.notifiers.openAppPath(appPathRevision, '/lessons?play=pkg-one#other');
    magican.notifiers.openAppPath(appPathRevision, '/lessons?play=pkg%2Fother');
    magican.notifiers.openAppPath(appPathRevision, '/live-work?selected=run-1');
  )js"));
  ASSERT_TRUE(base::test::RunUntil([&] { return !destinations.empty(); }));
  EXPECT_EQ((std::vector{
                GURL("chrome-untrusted://magican-app/live-work?selected=run-1")}),
            destinations);

  ASSERT_TRUE(content::ExecJs(contents, R"js(
    magican.notifiers.openAppPath(appPathRevision, '/settings/this-mac#privacy');
    magican.notifiers.openAppPath(appPathRevision, '/settings/this-mac?x=1#browser');
    magican.notifiers.openAppPath(appPathRevision, '/settings/this-mac#browser');
  )js"));
  ASSERT_TRUE(base::test::RunUntil([&] { return destinations.size() >= 2; }));
  EXPECT_EQ(2u, destinations.size());
#if BUILDFLAG(IS_MAC)
  EXPECT_EQ(GURL("chrome://magican-settings/#browser"), destinations.back());
#else
  EXPECT_EQ(GURL("chrome-untrusted://magican-app/everyday-magic"),
            destinations.back());
#endif

  ASSERT_TRUE(content::ExecJs(contents, R"js(
    magican.notifiers.openAppPath(appPathRevision, '/loom');
    magican.notifiers.openAppPath(appPathRevision, '/loom?left-loom=1#loom-running-heading');
    magican.notifiers.openAppPath(appPathRevision, '/loom#loom-running-heading');
  )js"));
  ASSERT_TRUE(base::test::RunUntil([&] { return destinations.size() >= 3; }));
  EXPECT_EQ(3u, destinations.size());
  EXPECT_EQ(GURL("chrome-untrusted://magican-app/loom#loom-running-heading"),
            destinations.back());

  ASSERT_TRUE(content::ExecJs(
      contents,
      "magican.notifiers.openAppPath(appPathRevision, "
      "'/chat?excerpt_draft=6f4f930e-3fd1-451b-b2eb-1f39545d8150')",
      content::EXECUTE_SCRIPT_NO_USER_GESTURE));
  ASSERT_TRUE(content::ExecJs(contents, R"js(
    if (!magican.notifiers.supportsSavedExcerptDraft) throw new Error('draft unavailable');
    magican.notifiers.openAppPath(appPathRevision, '/chat?q=do-not-send');
    magican.notifiers.openAppPath(appPathRevision, '/chat?excerpt_draft=bad');
    magican.notifiers.openAppPath(appPathRevision, '/chat?excerpt_draft=6f4f930e-3fd1-451b-b2eb-1f39545d8150&q=do-not-send');
    magican.notifiers.openAppPath(appPathRevision, '/chat?excerpt_draft=6f4f930e-3fd1-451b-b2eb-1f39545d8150');
  )js"));
  ASSERT_TRUE(base::test::RunUntil([&] { return destinations.size() >= 4; }));
  EXPECT_EQ(4u, destinations.size());
  EXPECT_EQ(GURL("chrome-untrusted://magican-app/chat?"
                 "excerpt_draft=6f4f930e-3fd1-451b-b2eb-1f39545d8150"),
            destinations.back());

  ASSERT_TRUE(content::ExecJs(
      contents,
      "magican.notifiers.openAppPath(appPathRevision, '/lessons?play=pkg%3Aone')",
      content::EXECUTE_SCRIPT_NO_USER_GESTURE));
  ASSERT_TRUE(content::ExecJs(
      contents,
      "magican.notifiers.openAppPath(appPathRevision, '/lessons?play=pkg%3Aone')"));
  ASSERT_TRUE(base::test::RunUntil([&] { return destinations.size() >= 5; }));
  EXPECT_EQ(5u, destinations.size());
  EXPECT_EQ(GURL("chrome-untrusted://magican-app/lessons?play=pkg%3Aone"),
            destinations.back());
}

IN_PROC_BROWSER_TEST_F(MagicanNotifiersPackagedBrowserTest,
                       WorkspaceRunsDestinationsKeepRouteAndGestureFences) {
  auto* browser_view = BrowserView::GetBrowserViewForBrowser(browser());
  auto& overlay = *browser_view->AddChildView(
      std::make_unique<magican::MagicanNotifiersView>(
          browser()->GetProfile(), /*profile_publishers_allowed=*/false));
  overlay.SetPageArea(gfx::Rect(0, 70, 640, 480), 650,
                      /*presentation=*/false);
  overlay.Load();
  auto* contents = overlay.GetWebContents();
  ASSERT_TRUE(content::WaitForLoadStop(contents));
  ASSERT_EQ(true, content::EvalJs(contents, R"js(
      (async () => {
        if (!window.magican?.notifiers) {
          await new Promise(resolve => {
            window.addEventListener('magican-notifiers-ready', resolve, {once: true});
            setTimeout(resolve, 3000);
          });
        }
        if (!window.magican?.notifiers) return false;
        magican.notifiers.subscribe(state => {
          if (state.type === 'geometry') {
            window.appPathRevision = state.revision;
            magican.notifiers.setHitRegions(state.revision, [
              {x: 500, y: 0, width: 36, height: 36},
            ]);
          }
        });
        return true;
      })()
    )js",
                                  content::EXECUTE_SCRIPT_NO_USER_GESTURE));
  ASSERT_TRUE(base::test::RunUntil([&] { return overlay.GetVisible(); }));
  EXPECT_FALSE(overlay.GetGeometry()->profile_publishers_allowed);

  std::vector<GURL> destinations;
  overlay.SetOpenAppPathCallback(
      base::BindLambdaForTesting([&](const GURL& url) {
        destinations.push_back(url);
        return false;
      }));

  ASSERT_TRUE(content::ExecJs(
      contents, "magican.notifiers.openAppPath(appPathRevision, '/attention')",
      content::EXECUTE_SCRIPT_NO_USER_GESTURE));
  ASSERT_TRUE(content::ExecJs(
      contents,
      "magican.notifiers.openAppPath(appPathRevision + 1, '/attention')"));
  ASSERT_TRUE(content::ExecJs(
      contents, "magican.notifiers.openAppPath(appPathRevision, '/feed')"));
  EXPECT_TRUE(destinations.empty());

  ASSERT_TRUE(content::ExecJs(
      contents,
      "magican.notifiers.openAppPath(appPathRevision, '/attention')"));
  ASSERT_TRUE(content::ExecJs(
      contents,
      "magican.notifiers.openAppPath(appPathRevision, '/live-work')"));
  ASSERT_TRUE(content::ExecJs(contents,
                              "magican.notifiers.openAppPath(appPathRevision, "
                              "'/loom#loom-running-heading')"));
  EXPECT_EQ(
      (std::vector{
          GURL("chrome-untrusted://magican-app/attention"),
          GURL("chrome-untrusted://magican-app/live-work"),
          GURL("chrome-untrusted://magican-app/loom#loom-running-heading"),
      }),
      destinations);
}

IN_PROC_BROWSER_TEST_F(MagicanNotifiersPackagedBrowserTest,
                       PageContextOnlyValidForTheActivePageRevision) {
  ASSERT_TRUE(embedded_test_server()->Start());
  const GURL first = embedded_test_server()->GetURL("/title1.html");
  const GURL second = embedded_test_server()->GetURL("/title2.html");
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), first));

  auto* browser_view = BrowserView::GetBrowserViewForBrowser(browser());
  magican::MagicanNotifiersView* overlay = nullptr;
  for (views::View* child : browser_view->children()) {
    if (auto* candidate =
            views::AsViewClass<magican::MagicanNotifiersView>(child)) {
      overlay = candidate;
      break;
    }
  }
  ASSERT_TRUE(overlay);
  auto* contents = overlay->GetWebContents();
  ASSERT_TRUE(contents);
  ASSERT_TRUE(content::WaitForLoadStop(contents));
  ASSERT_EQ(true, content::EvalJs(contents, R"js(
      (async () => {
        if (!window.magican?.notifiers) {
          await new Promise(resolve => {
            window.addEventListener('magican-notifiers-ready', resolve, {once: true});
            setTimeout(resolve, 3000);
          });
        }
        if (!window.magican?.notifiers) return false;
        magican.notifiers.subscribe(state => {
          if (state.type !== 'geometry') return;
          window.pageRevision = state.revision;
          magican.notifiers.setHitRegions(state.revision, [
            {x: 10, y: 0, width: 36, height: 36},
          ]);
        });
        return true;
      })()
    )js", content::EXECUTE_SCRIPT_NO_USER_GESTURE));
  ASSERT_TRUE(base::test::RunUntil([&] { return overlay->IsDrawn(); }));

  constexpr char kCaptureFirstPage[] = R"js(
    (async () => {
      window.firstPage = await magican.notifiers.readPageContext(pageRevision);
      return firstPage?.url ?? '';
    })()
  )js";
  EXPECT_EQ("", content::EvalJs(contents, kCaptureFirstPage,
                               content::EXECUTE_SCRIPT_NO_USER_GESTURE));
  ASSERT_EQ(first.spec(), content::EvalJs(contents, kCaptureFirstPage));
  // The scoped reader must not fall back to the profile-owned publisher.
  EXPECT_EQ(true, content::EvalJs(contents, R"js(
    (async () =>
      await magican.notifiers.readWorkspacePageMemory(pageRevision) === null
    )()
  )js"));
  // Even with a real gesture, the shared-profile overlay cannot save through
  // the bound workspace method or mint a write lease.
  EXPECT_EQ(false, content::EvalJs(contents, R"js(
    magican.notifiers.saveWorkspacePageNote(
        pageRevision, firstPage.lease, 'Workspace-only note',
        '2d58a156a68d423c8708812139ba1651')
  )js"));
  constexpr char kValidateFirstPage[] =
      "magican.notifiers.validatePageContext(firstPage.revision, "
      "firstPage.lease)";
  ASSERT_EQ(true, content::EvalJs(contents, kValidateFirstPage,
                                 content::EXECUTE_SCRIPT_NO_USER_GESTURE));

  ASSERT_TRUE(ui_test_utils::NavigateToURLWithDisposition(
      browser(), second, WindowOpenDisposition::kNewForegroundTab,
      ui_test_utils::BROWSER_TEST_WAIT_FOR_LOAD_STOP));
  ASSERT_TRUE(base::test::RunUntil([&] { return overlay->IsDrawn(); }));
  EXPECT_EQ(false, content::EvalJs(contents, kValidateFirstPage,
                                  content::EXECUTE_SCRIPT_NO_USER_GESTURE));
  ASSERT_EQ(second.spec(), content::EvalJs(contents, R"js(
      (async () => {
        window.secondPage = await magican.notifiers.readPageContext(pageRevision);
        return secondPage && secondPage.revision !== firstPage.revision &&
            secondPage.lease !== firstPage.lease ? secondPage.url : '';
      })()
    )js"));

  auto* other_browser = CreateBrowser(browser()->GetProfile());
  auto* other_view = BrowserView::GetBrowserViewForBrowser(other_browser);
  ASSERT_TRUE(other_view);
  other_view->GetWidget()->Activate();
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return !browser_view->GetWidget()->IsActive(); }));
  browser_view->GetWidget()->Activate();
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return browser_view->GetWidget()->IsActive(); }));
  EXPECT_EQ(false, content::EvalJs(
      contents,
      "magican.notifiers.validatePageContext(secondPage.revision, "
      "secondPage.lease)",
      content::EXECUTE_SCRIPT_NO_USER_GESTURE));
}
#endif
