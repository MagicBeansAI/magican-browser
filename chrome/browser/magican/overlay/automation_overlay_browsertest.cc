// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <optional>
#include <vector>

#include "base/test/bind.h"
#include "base/test/scoped_feature_list.h"
#include "build/build_config.h"
#include "chrome/browser/magican/automation/lane_registry.h"
#include "chrome/browser/magican/overlay/automation_overlay_controller.h"
#include "chrome/browser/magican/overlay/automation_overlay_lane_observer.h"
#include "chrome/browser/magican/wheel/fake_wheel_state_provider.h"
#include "chrome/browser/tab_list/tab_list_interface.h"
#include "chrome/common/magican_features.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "base/run_loop.h"
#include "base/test/scoped_run_loop_timeout.h"
#include "base/test/test_future.h"
#include "base/time/time.h"
#include "chrome/browser/magican/shell/tutor_coach_overlay.h"
#include "content/public/browser/render_frame_host.h"
#include "third_party/blink/public/common/input/web_mouse_wheel_event.h"
#include "ui/events/keycodes/dom/dom_code.h"
#include "ui/events/keycodes/dom/dom_key.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/vector2d.h"
#endif

namespace magican {

namespace {

bool WaitForOverlay(content::WebContents* contents, bool expected) {
  return content::EvalJs(contents, content::JsReplace(R"(
    new Promise(resolve => {
      const matches = () => Boolean(document.querySelector(
          '[data-magican-automation-overlay]')) === $1;
      if (matches()) {
        resolve(true);
        return;
      }
      const observer = new MutationObserver(() => {
        if (matches()) {
          observer.disconnect();
          clearTimeout(timeout);
          resolve(true);
        }
      });
      const timeout = setTimeout(() => {
        observer.disconnect();
        resolve(false);
      }, 5000);
      observer.observe(document.documentElement, {childList: true});
    })
  )",
                                                      expected))
      .ExtractBool();
}

}  // namespace

class AutomationOverlayBrowserTest : public InProcessBrowserTest {
 protected:
  void FlushPendingMove(AutomationOverlayController& controller) {
    ASSERT_TRUE(controller.move_timer_.IsRunning());
    controller.move_timer_.FireNow();
  }

};

namespace {

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
IN_PROC_BROWSER_TEST_F(AutomationOverlayBrowserTest,
                       TutorCoachResolvesOneVisibleOriginalPageTarget) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* contents = GetTabListInterface()->GetActiveTab()->GetContents();
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title1.html")));
  content::SimulateEndOfPaintHoldingOnPrimaryMainFrame(contents);
  ASSERT_TRUE(content::ExecJs(contents, R"(
    document.body.innerHTML = `
      <button style="position:fixed;left:15px;top:25px;width:70px;height:40px">
        <span aria-hidden="true">Ignored</span><span><b>Share</b></span>
      </button>`;
  )"));
  base::test::TestFuture<std::optional<shell::DrawRect>> located;
  shell::ResolveTutorCoachTarget(*contents->GetPrimaryMainFrame(),
                                 "the Share button", located.GetCallback());
  const auto rect = located.Take();
  ASSERT_TRUE(rect);
  EXPECT_DOUBLE_EQ(15, rect->x);
  EXPECT_DOUBLE_EQ(25, rect->y);
  EXPECT_DOUBLE_EQ(70, rect->width);

  ASSERT_TRUE(content::ExecJs(contents, R"(
    const duplicate = document.querySelector('button').cloneNode(true);
    duplicate.style.left = '220px';
    document.body.append(duplicate);
  )"));
  base::test::TestFuture<std::optional<shell::DrawRect>> ambiguous;
  shell::ResolveTutorCoachTarget(*contents->GetPrimaryMainFrame(),
                                 "the Share button", ambiguous.GetCallback());
  EXPECT_FALSE(ambiguous.Take());

  ASSERT_TRUE(content::ExecJs(contents, R"(
    const complexDuplicate = document.querySelector('button + button');
    for (let i = 0; i < 64; i++) {
      const hidden = document.createElement('span');
      hidden.hidden = true;
      complexDuplicate.prepend(hidden);
    }
  )"));
  base::test::TestFuture<std::optional<shell::DrawRect>> uncertain;
  shell::ResolveTutorCoachTarget(*contents->GetPrimaryMainFrame(),
                                 "the Share button", uncertain.GetCallback());
  EXPECT_FALSE(uncertain.Take());

  ASSERT_TRUE(content::ExecJs(
      contents, "document.querySelector('button + button').remove();"));
  // The wheel arrives while the sample is in flight and before any overlay
  // can be painted. Even this fixed-position target needs a fresh sample.
  base::test::TestFuture<std::optional<shell::DrawRect>> stale;
  shell::ResolveTutorCoachTarget(*contents->GetPrimaryMainFrame(),
                                 "the Share button", stale.GetCallback());
  content::SimulateMouseWheelEvent(contents, gfx::Point(30, 30),
                                   gfx::Vector2d(0, -120),
                                   blink::WebMouseWheelEvent::kPhaseBegan);
  EXPECT_FALSE(stale.Take());
}

IN_PROC_BROWSER_TEST_F(AutomationOverlayBrowserTest,
                       TutorRevealRefusesAmbiguityAndDoesNotClick) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* contents = GetTabListInterface()->GetActiveTab()->GetContents();
  const auto page = embedded_test_server()->GetURL("/title1.html");
  ASSERT_TRUE(content::NavigateToURL(contents, page));
  content::SimulateEndOfPaintHoldingOnPrimaryMainFrame(contents);
  ASSERT_TRUE(content::ExecJs(contents, R"(
    document.body.innerHTML = `
      <button style="display:block;margin-top:4000px">Share</button>
      <button>Share</button>`;
  )"));
  base::test::TestFuture<bool> ambiguous;
  shell::RevealTutorCoachControl(*contents->GetPrimaryMainFrame(),
                                {"button", "Share"}, page,
                                ambiguous.GetCallback());
  EXPECT_FALSE(ambiguous.Get());
  EXPECT_EQ(0, content::EvalJs(contents, "scrollY"));

  ASSERT_TRUE(content::ExecJs(contents, R"(
    document.querySelector('button + button').remove();
    window.clicked = false;
    document.querySelector('button').onclick = () => { window.clicked = true; };
  )"));
  base::test::TestFuture<bool> revealed;
  shell::RevealTutorCoachControl(*contents->GetPrimaryMainFrame(),
                                {"button", "Share"}, page,
                                revealed.GetCallback());
  EXPECT_TRUE(revealed.Get());
  EXPECT_EQ(true, content::EvalJs(contents, "scrollY > 0"));
  EXPECT_EQ(false, content::EvalJs(contents, "window.clicked"));
}

IN_PROC_BROWSER_TEST_F(AutomationOverlayBrowserTest,
                       TutorCoachStaysWithTheProducingDocument) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab();
  auto* contents = tab->GetContents();
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title1.html")));
  ASSERT_TRUE(
      content::ExecJs(contents, "document.body.style.minHeight = '400vh'"));
  contents->Focus();
  content::SimulateEndOfPaintHoldingOnPrimaryMainFrame(contents);
  const auto source = contents->GetPrimaryMainFrame()->GetWeakDocumentPtr();
  shell::TutorCoachOverlay overlay(
      base::BindLambdaForTesting([&] { return source; }));
  std::vector<bool> marks;
  base::RunLoop* wait_for_clear = nullptr;
  auto observation = shell::ObserveTutorCoachMarks(base::BindLambdaForTesting(
      [&](content::WebContents* marked, const shell::TutorCoachMark* mark) {
        EXPECT_EQ(contents, marked);
        if (mark) {
          EXPECT_EQ(contents->GetPrimaryMainFrame(),
                    mark->document.AsRenderFrameHostIfValid());
        }
        marks.push_back(mark != nullptr);
        if (!mark && wait_for_clear) {
          wait_for_clear->Quit();
        }
      }));
  shell::DrawPresentation presentation;
  presentation.visible = true;
  presentation.lesson_step = shell::LessonStepTarget{
      .lesson_id = "lesson",
      .execution_id = "execution",
      .tab_revision = "first-document",
      .producer_tab = tab->GetHandle().raw_value(),
      .step_id = "step",
      .step_index = 1,
      .step_count = 1,
      .title = "The target",
      .instruction = "Try it here",
      .element_rect = {10, 10, 80, 25},
      .cursor_x = 30,
      .cursor_y = 20,
  };
  EXPECT_TRUE(overlay.Acquire(presentation));
  EXPECT_TRUE(overlay.Acquire(presentation));
  content::SimulateKeyPressWithoutChar(contents, ui::DomKey::PAGE_DOWN,
                                       ui::DomCode::PAGE_DOWN, ui::VKEY_NEXT,
                                       false, false, false, false);
  EXPECT_TRUE(content::EvalJs(contents, R"(
    new Promise(resolve => {
      if (scrollY > 0) { resolve(true); return; }
      addEventListener('scroll', () => resolve(scrollY > 0), {once: true});
      setTimeout(() => resolve(false), 3000);
    })
  )")
                  .ExtractBool());
  EXPECT_NE(nullptr, source.AsRenderFrameHostIfValid());
  EXPECT_FALSE(overlay.Acquire(presentation));
  EXPECT_EQ((std::vector<bool>{true, false}), marks);

  presentation.lesson_step->step_id = "after-key-scroll";
  ASSERT_TRUE(overlay.Acquire(presentation));
  base::test::ScopedRunLoopTimeout timeout(FROM_HERE, base::Seconds(5));
  base::RunLoop wheel_clear;
  wait_for_clear = &wheel_clear;
  content::SimulateMouseWheelEvent(contents, gfx::Point(30, 30),
                                   gfx::Vector2d(0, -120),
                                   blink::WebMouseWheelEvent::kPhaseBegan);
  wheel_clear.Run();
  wait_for_clear = nullptr;
  EXPECT_FALSE(overlay.Acquire(presentation));
  EXPECT_EQ((std::vector<bool>{true, false, true, false}), marks);

  presentation.lesson_step->step_id = "after-wheel-scroll";
  ASSERT_TRUE(overlay.Acquire(presentation));
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title2.html")));
  EXPECT_FALSE(overlay.Acquire(presentation));
  EXPECT_EQ((std::vector<bool>{true, false, true, false, true, false}), marks);
}
#endif

IN_PROC_BROWSER_TEST_F(AutomationOverlayBrowserTest, DisplayFollowsDocument) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab();
  content::WebContents* contents = tab->GetContents();
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title1.html")));
  EXPECT_TRUE(WaitForOverlay(contents, false));

  auto* controller =
      AutomationOverlayController::GetOrCreateForWebContents(contents);
  controller->Update(mojom::OverlayState::kRunning);
  ASSERT_TRUE(WaitForOverlay(contents, true));
  EXPECT_EQ(true, content::EvalJs(contents, R"(
    (() => {
      const host = document.querySelector('[data-magican-automation-overlay]');
      return !host.shadowRoot && getComputedStyle(host).pointerEvents === 'none'
          && typeof globalThis.magicanAutomationOverlay === 'undefined';
    })()
  )"));

  auto prior_command =
      controller->BeginCommand(tab->GetHandle().raw_value(), {});
  ASSERT_TRUE(prior_command);
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title2.html")));
  EXPECT_NE(prior_command->document.AsRenderFrameHostIfValid(),
            contents->GetPrimaryMainFrame());
  ASSERT_TRUE(WaitForOverlay(contents, true));

  controller->Clear();
  EXPECT_TRUE(WaitForOverlay(contents, false));
}

IN_PROC_BROWSER_TEST_F(AutomationOverlayBrowserTest, LeavesInternalPagesAlone) {
  auto* tab = GetTabListInterface()->GetActiveTab();
  content::WebContents* contents = tab->GetContents();
  ASSERT_TRUE(content::NavigateToURL(contents, GURL("about:blank")));
  auto* controller =
      AutomationOverlayController::GetOrCreateForWebContents(contents);
  controller->Update(mojom::OverlayState::kRunning);
  EXPECT_FALSE(controller->BeginCommand(tab->GetHandle().raw_value(), {}));
  EXPECT_TRUE(WaitForOverlay(contents, false));
}

class WheelOverlayEffectsBrowserTest : public AutomationOverlayBrowserTest {
 public:
  WheelOverlayEffectsBrowserTest() {
    feature_.InitAndEnableFeature(chrome::features::kMagicanPhase3);
  }

 protected:
  void SetUpOnMainThread() override {
    AutomationOverlayBrowserTest::SetUpOnMainThread();
    wheel::SetWheelStateProvider(&provider_);
  }

  void TearDownOnMainThread() override {
    wheel::SetWheelStateProvider(nullptr);
    AutomationOverlayBrowserTest::TearDownOnMainThread();
  }

  base::test::ScopedFeatureList feature_;
  wheel::FakeWheelStateProvider provider_;
};

IN_PROC_BROWSER_TEST_F(WheelOverlayEffectsBrowserTest,
                       FencesDelayedMovesAndCompletionAtSend) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab();
  auto* contents = tab->GetContents();
  const auto key = tab->GetHandle().raw_value();
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title1.html")));

  automation::LaneRegistry registry;
  AutomationOverlayLaneObserver observer(registry);
  automation::LaneStatus status;
  status.lane = "wheel-effects";
  status.execution_id = "execution-1";
  status.status = automation::LaneRunStatus::kRunning;
  registry.GrantLane(status.lane);
  registry.AddConnection(status.lane);
  provider_.Publish(key, wheel::WheelDriver::kMagican);
  ASSERT_TRUE(registry.Own(status.lane, key));
  registry.observers().SetStatus(status);
  ASSERT_TRUE(WaitForOverlay(contents, true));

  auto* controller = AutomationOverlayController::FromWebContents(contents);
  ASSERT_TRUE(controller);
  std::vector<mojom::OverlayEffectPhase> phases;
  auto mark_subscription =
      ObserveAutomationPageMarks(base::BindLambdaForTesting(
          [&](content::WebContents*, const AutomationPageMark* mark) {
            if (mark) {
              phases.push_back(mark->phase);
            }
          }));

  automation::LaneCommand cmd;
  cmd.lane = status.lane;
  cmd.tab = key;
  cmd.method = "Input.dispatchMouseEvent";
  cmd.pointer_event = automation::LanePointerEvent::kMove;
  cmd.command_id = 1;
  registry.observers().NotifyCommandWillDispatch(cmd);
  ASSERT_NO_FATAL_FAILURE(FlushPendingMove(*controller));
  ASSERT_EQ(phases, (std::vector{mojom::OverlayEffectPhase::kPreview}));

  cmd.command_id++;
  registry.observers().NotifyCommandWillDispatch(cmd);
  provider_.SetSnapshot(key, wheel::WheelDriver::kYou);
  ASSERT_NO_FATAL_FAILURE(FlushPendingMove(*controller));
  EXPECT_EQ(phases.size(), 1u);

  provider_.Publish(key, wheel::WheelDriver::kMagican);
  cmd.command_id++;
  cmd.pointer_event = automation::LanePointerEvent::kRelease;
  registry.observers().NotifyCommandWillDispatch(cmd);
  ASSERT_EQ(phases.size(), 2u);

  // Same driver before delivery, but a different authority revision.
  provider_.SetSnapshot(key, std::nullopt);
  provider_.SetSnapshot(key, wheel::WheelDriver::kMagican);
  registry.observers().NotifyCommandCompleted(cmd, std::nullopt);
  EXPECT_EQ(phases.size(), 2u);

  provider_.Notify(key);
  cmd.command_id++;
  registry.observers().NotifyCommandWillDispatch(cmd);
  registry.observers().NotifyCommandCompleted(cmd, std::nullopt);
  ASSERT_EQ(phases.size(), 4u);
  EXPECT_EQ(phases.back(), mojom::OverlayEffectPhase::kComplete);
}

IN_PROC_BROWSER_TEST_F(AutomationOverlayBrowserTest, DisplayFollowsLane) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  tabs::TabInterface* tab = GetTabListInterface()->GetActiveTab();
  content::WebContents* contents = tab->GetContents();
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title1.html")));

  automation::LaneRegistry registry;
  AutomationOverlayLaneObserver observer(registry);
  automation::LaneStatus status;
  status.lane = "lane-1";
  status.execution_id = "execution-1";
  status.status = automation::LaneRunStatus::kPaused;
  registry.GrantLane(status.lane);
  registry.observers().SetStatus(status);
  EXPECT_TRUE(WaitForOverlay(contents, false));

  const automation::TabKey key = tab->GetHandle().raw_value();
  ASSERT_TRUE(registry.Own(status.lane, key));
  ASSERT_TRUE(WaitForOverlay(contents, true));

  status.status = automation::LaneRunStatus::kRunning;
  registry.observers().SetStatus(status);
  EXPECT_TRUE(WaitForOverlay(contents, false));
  registry.AddConnection(status.lane);
  ASSERT_TRUE(WaitForOverlay(contents, true));
  EXPECT_EQ(0, registry.RemoveConnection(status.lane));
  EXPECT_TRUE(WaitForOverlay(contents, false));

  status.status = automation::LaneRunStatus::kPaused;
  registry.observers().SetStatus(status);
  ASSERT_TRUE(WaitForOverlay(contents, true));
  registry.DropTab(key);
  EXPECT_TRUE(WaitForOverlay(contents, false));

  registry.GrantLane(status.lane);
  registry.observers().SetStatus(status);
  ASSERT_TRUE(registry.Own(status.lane, key));
  ASSERT_TRUE(WaitForOverlay(contents, true));
  EXPECT_TRUE(registry.RevokeLane(status.lane));
  EXPECT_TRUE(WaitForOverlay(contents, false));
  ASSERT_TRUE(registry.observers().GetStatus(status.lane));

  registry.GrantLane(status.lane);
  registry.DropTab(key);
  ASSERT_TRUE(registry.Own(status.lane, key));
  EXPECT_TRUE(WaitForOverlay(contents, false));
  status.execution_id = "new-execution";
  registry.observers().SetStatus(status);
  EXPECT_TRUE(WaitForOverlay(contents, true));
}

}  // namespace

}  // namespace magican
