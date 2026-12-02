// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/overlay/automation_overlay_controls.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/run_loop.h"
#include "base/test/run_until.h"
#include "base/test/scoped_feature_list.h"
#include "base/values.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/automation/lane_registry.h"
#include "chrome/browser/magican/overlay/automation_overlay_lane_observer.h"
#include "chrome/browser/magican/wheel/fake_wheel_state_provider.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/tab_list/tab_list_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/magican_features.h"
#include "chrome/grit/generated_resources.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/interactive_test_utils.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "content/public/test/test_devtools_protocol_client.h"
#include "content/public/test/test_navigation_observer.h"
#include "net/test/embedded_test_server/controllable_http_response.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "third_party/blink/public/common/input/web_mouse_event.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/test/ui_controls.h"
#include "ui/events/event_constants.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/geometry/point.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "ui/views/window/dialog_client_view.h"
#include "ui/views/window/dialog_delegate.h"

namespace magican {

namespace {

using Action = AutomationOverlayControls::Action;
using automation::LaneRunStatus;

constexpr char kLane[] = "overlay-controls";
constexpr char kPendingNavigationPath[] = "/pending-overlay-navigation";

struct Request {
  std::string lane;
  std::string execution_id;
  Action action;
};

class AutomationOverlayControlsInteractiveTest : public InProcessBrowserTest {
 protected:
  void SetUpOnMainThread() override {
    pending_navigation_.emplace(embedded_test_server(), kPendingNavigationPath);
    embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
    ASSERT_TRUE(embedded_test_server()->Start());
    ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  }

  void Navigate(content::WebContents* contents, std::string_view path) {
    ASSERT_TRUE(
        content::NavigateToURL(contents, embedded_test_server()->GetURL(path)));
  }

  AutomationOverlayLaneObserver::ControlRequestHandler Handler() {
    return base::BindRepeating(
        &AutomationOverlayControlsInteractiveTest::RecordRequest,
        base::Unretained(this));
  }

  bool RecordRequest(automation::TabKey tab,
                     std::string_view lane,
                     std::string_view execution_id,
                     Action action) {
    requests_.push_back({std::string(lane), std::string(execution_id), action});
    return true;
  }

  AutomationOverlayControls* ControlsFor(content::WebContents* contents) {
    return AutomationOverlayControls::FromWebContents(contents);
  }

  views::View* WaitForButton(content::WebContents* contents,
                             Action action,
                             bool enabled) {
    views::View* button = nullptr;
    if (!base::test::RunUntil([&] {
          auto* controls = ControlsFor(contents);
          button = controls ? controls->GetButtonForTesting(action) : nullptr;
          return button && button->GetEnabled() == enabled &&
                 button->GetWidget()->IsVisible();
        })) {
      return nullptr;
    }
    return button;
  }

  void ClickButton(views::View* button) {
    ASSERT_TRUE(button);
    auto* widget = button->GetWidget();
    widget->widget_delegate()
        ->AsDialogDelegate()
        ->GetDialogClientView()
        ->ResetViewShownTimeStampForTesting();
    const gfx::NativeWindow window = widget->GetNativeWindow();
    ASSERT_TRUE(ui_test_utils::SendMouseMoveSync(
        button->GetBoundsInScreen().CenterPoint(), window));
    ASSERT_TRUE(ui_test_utils::SendMouseEventsSync(
        ui_controls::LEFT, ui_controls::DOWN | ui_controls::UP, window));
  }

  std::optional<net::test_server::ControllableHttpResponse> pending_navigation_;
  std::vector<Request> requests_;
};

class WheelOverlayControlsInteractiveTest
    : public AutomationOverlayControlsInteractiveTest {
 public:
  WheelOverlayControlsInteractiveTest() {
    feature_.InitAndEnableFeature(chrome::features::kMagicanPhase3);
  }

 protected:
  void SetUpOnMainThread() override {
    AutomationOverlayControlsInteractiveTest::SetUpOnMainThread();
    wheel::SetWheelStateProvider(&provider_);
  }

  void TearDownOnMainThread() override {
    wheel::SetWheelStateProvider(nullptr);
    AutomationOverlayControlsInteractiveTest::TearDownOnMainThread();
  }

  bool WaitForSubtitle(content::WebContents* contents, int label) {
    const auto subtitle = l10n_util::GetStringUTF16(label);
    return base::test::RunUntil([&] {
      const auto* controls = ControlsFor(contents);
      return controls && controls->GetSubtitleForTesting() == subtitle;
    });
  }

  base::test::ScopedFeatureList feature_;
  wheel::FakeWheelStateProvider provider_;
};

IN_PROC_BROWSER_TEST_F(WheelOverlayControlsInteractiveTest,
                       NeedsYouWithNoStatusAndClickTimeRevisionFence) {
  auto* tab = GetTabListInterface()->GetActiveTab();
  auto* contents = tab->GetContents();
  const auto key = tab->GetHandle().raw_value();
  ASSERT_NO_FATAL_FAILURE(Navigate(contents, "/title1.html"));

  automation::LaneRegistry registry;
  AutomationOverlayLaneObserver observer(registry, Handler());
  observer.SetControlConnectionAvailable(true);
  registry.GrantLane(kLane);
  ASSERT_TRUE(registry.Own(kLane, key));

  provider_.Publish(key, wheel::WheelDriver::kNeedsYou);
  ASSERT_TRUE(WaitForSubtitle(contents, IDS_MAGICAN_WHEEL_NEEDS_YOU));
  auto* controls = ControlsFor(contents);
  EXPECT_FALSE(controls->GetButtonForTesting(Action::kDone));
  EXPECT_FALSE(controls->GetButtonForTesting(Action::kCancel));

  automation::LaneStatus status;
  status.lane = kLane;
  status.execution_id = "handoff";
  status.status = LaneRunStatus::kWaitingUser;
  status.escalation = "loop_detected";
  registry.observers().SetStatus(status);
  ASSERT_TRUE(WaitForButton(contents, Action::kDone, true));
  EXPECT_TRUE(controls->GetButtonForTesting(Action::kKeepTrying));
  EXPECT_TRUE(controls->GetButtonForTesting(Action::kCancel));
  EXPECT_FALSE(controls->GetButtonForTesting(Action::kResume));
  EXPECT_FALSE(controls->GetButtonForTesting(Action::kStop));

  auto stale = controls->GetButtonCallbackForTesting(Action::kDone);
  provider_.SetSnapshot(key, wheel::WheelDriver::kNeedsYou);
  stale.Run();
  EXPECT_TRUE(requests_.empty());
  provider_.Notify(key);
  auto* done = WaitForButton(contents, Action::kDone, true);
  ASSERT_NO_FATAL_FAILURE(ClickButton(done));
  ASSERT_TRUE(base::test::RunUntil([&] { return !requests_.empty(); }));
  ASSERT_EQ(1u, requests_.size());
  EXPECT_EQ(Action::kDone, requests_[0].action);
  EXPECT_EQ("handoff", requests_[0].execution_id);

  status.status = LaneRunStatus::kRunning;
  status.escalation.reset();
  registry.observers().SetStatus(status);
  provider_.Publish(key, wheel::WheelDriver::kYou);
  ASSERT_TRUE(WaitForSubtitle(contents, IDS_MAGICAN_WHEEL_YOU));
  EXPECT_FALSE(controls->GetButtonForTesting(Action::kDone));
  // No scoped client is attached and the server has not acknowledged pause.
  EXPECT_TRUE(WaitForButton(contents, Action::kResume, true));
  EXPECT_TRUE(WaitForButton(contents, Action::kStop, true));
}

IN_PROC_BROWSER_TEST_F(AutomationOverlayControlsInteractiveTest,
                       WheelTakeoverChecksInputProvenanceAndWindowActivation) {
  auto* tab = GetTabListInterface()->GetActiveTab();
  auto* contents = tab->GetContents();
  ASSERT_NO_FATAL_FAILURE(Navigate(contents, "/title1.html"));
  content::SimulateEndOfPaintHoldingOnPrimaryMainFrame(contents);

  automation::BrowserAutomationHost host;
  host.StartWheel();
  auto devtools = content::DevToolsAgentHost::GetOrCreateFor(contents);
  ASSERT_TRUE(host.FindTarget(devtools->GetId()));
  host.registry().GrantLane(kLane);
  const auto key = tab->GetHandle().raw_value();
  ASSERT_TRUE(host.registry().Own(kLane, key));
  ASSERT_TRUE(host.WheelMutationRevision(key));

  const auto click_with_modifier = [contents](int modifiers) {
    content::InputEventAckWaiter down(
        contents->GetPrimaryMainFrame()->GetRenderWidgetHost(),
        blink::WebInputEvent::Type::kMouseDown);
    content::SimulateMouseClick(contents, modifiers,
                                blink::WebMouseEvent::Button::kLeft);
    down.Wait();
  };
  click_with_modifier(blink::WebInputEvent::kFromDebugger);
  EXPECT_TRUE(host.WheelMutationRevision(key));
  click_with_modifier(blink::WebInputEvent::kFromMagican);
  EXPECT_TRUE(host.WheelMutationRevision(key));

  auto* background = GetTabListInterface()->OpenTab(
      embedded_test_server()->GetURL("/title2.html"), 1, /*foreground=*/false);
  ASSERT_TRUE(background);
  ASSERT_FALSE(background->IsVisible());
  auto* background_contents = background->GetContents();
  ASSERT_TRUE(content::WaitForLoadStop(background_contents));
  auto background_devtools =
      content::DevToolsAgentHost::GetOrCreateFor(background_contents);
  ASSERT_TRUE(host.FindTarget(background_devtools->GetId()));
  const auto background_key = background->GetHandle().raw_value();
  ASSERT_TRUE(host.registry().Own(kLane, background_key));
  content::SimulateMouseClick(background_contents,
                              blink::WebInputEvent::kNoModifiers,
                              blink::WebMouseEvent::Button::kLeft);
  base::RunLoop().RunUntilIdle();
  EXPECT_TRUE(host.WheelMutationRevision(background_key));

  auto* other =
      CreateBrowser(Profile::FromBrowserContext(contents->GetBrowserContext()));
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(other));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return !tab->GetBrowserWindowInterface()->IsActive(); }));
  content::SimulateMouseClick(contents, blink::WebInputEvent::kNoModifiers,
                              blink::WebMouseEvent::Button::kLeft);
  base::RunLoop().RunUntilIdle();
  EXPECT_TRUE(host.WheelMutationRevision(key));

  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  const gfx::NativeWindow window = contents->GetTopLevelNativeWindow();
  ASSERT_TRUE(ui_test_utils::SendMouseMoveSync(
      contents->GetRenderWidgetHostView()->GetViewBounds().CenterPoint(),
      window));
  ASSERT_TRUE(ui_test_utils::SendMouseEventsSync(
      ui_controls::LEFT, ui_controls::DOWN | ui_controls::UP, window));
  EXPECT_TRUE(
      base::test::RunUntil([&] { return !host.WheelMutationRevision(key); }));
}

IN_PROC_BROWSER_TEST_F(AutomationOverlayControlsInteractiveTest,
                       OnlyNativeInputDispatches) {
  tabs::TabInterface* tab = GetTabListInterface()->GetActiveTab();
  content::WebContents* contents = tab->GetContents();
  ASSERT_NO_FATAL_FAILURE(Navigate(contents, "/title1.html"));

  automation::LaneRegistry registry;
  AutomationOverlayLaneObserver observer(registry, Handler());
  observer.SetControlConnectionAvailable(true);
  registry.GrantLane(kLane);
  ASSERT_TRUE(registry.Own(kLane, tab->GetHandle().raw_value()));
  automation::LaneStatus status;
  status.lane = kLane;
  status.execution_id = "first";
  status.status = LaneRunStatus::kPaused;
  registry.observers().SetStatus(status);
  views::View* resume = WaitForButton(contents, Action::kResume, true);
  ASSERT_TRUE(resume);

  ASSERT_TRUE(content::ExecJs(contents, R"(
    window.pageClicks = [];
    document.addEventListener('click', event => pageClicks.push(event.isTrusted));
    document.body.click();
  )"));
  EXPECT_EQ(false, content::EvalJs(contents, "pageClicks[0]"));
  EXPECT_TRUE(requests_.empty());

  // A pointer sent to the inspected web page at the bubble button's screen
  // position still clicks the page. The cross-check proves input reached Blink.
  auto* page_view = contents->GetRenderWidgetHostView();
  ASSERT_TRUE(page_view);
  gfx::Point viewport_point = resume->GetBoundsInScreen().CenterPoint();
  ASSERT_TRUE(page_view->GetViewBounds().Contains(viewport_point));
  viewport_point -= page_view->GetViewBounds().OffsetFromOrigin();

  content::TestDevToolsProtocolClient cdp;
  cdp.AttachToWebContents(contents);
  base::DictValue event;
  event.Set("x", viewport_point.x());
  event.Set("y", viewport_point.y());
  event.Set("button", "left");
  event.Set("clickCount", 1);
  event.Set("type", "mousePressed");
  event.Set("buttons", 1);
  ASSERT_TRUE(cdp.SendCommandSync("Input.dispatchMouseEvent", event.Clone()));
  event.Set("type", "mouseReleased");
  event.Set("buttons", 0);
  ASSERT_TRUE(
      cdp.SendCommandSync("Input.dispatchMouseEvent", std::move(event)));
  EXPECT_EQ(true, content::EvalJs(contents, "pageClicks[1]"));
  EXPECT_TRUE(requests_.empty());
  cdp.DetachProtocolClient();

  ASSERT_NO_FATAL_FAILURE(ClickButton(resume));
  ASSERT_TRUE(base::test::RunUntil([&] { return !requests_.empty(); }));
  ASSERT_EQ(1u, requests_.size());
  EXPECT_EQ(kLane, requests_[0].lane);
  EXPECT_EQ("first", requests_[0].execution_id);
  EXPECT_EQ(Action::kResume, requests_[0].action);
  EXPECT_EQ(2, content::EvalJs(contents, "pageClicks.length"));
  ASSERT_TRUE(WaitForButton(contents, Action::kResume, false));
}

IN_PROC_BROWSER_TEST_F(AutomationOverlayControlsInteractiveTest,
                       RejectsStaleRevisionsAndSharesPendingAcrossTabs) {
  auto* tab_list = GetTabListInterface();
  tabs::TabInterface* first = tab_list->GetActiveTab();
  content::WebContents* first_contents = first->GetContents();
  ASSERT_NO_FATAL_FAILURE(Navigate(first_contents, "/title1.html"));
  tabs::TabInterface* second =
      tab_list->OpenTab(embedded_test_server()->GetURL("/title2.html"), 1,
                        /*foreground=*/false);
  ASSERT_TRUE(second);
  content::WebContents* second_contents = second->GetContents();
  ASSERT_TRUE(content::WaitForLoadStop(second_contents));

  automation::LaneRegistry registry;
  AutomationOverlayLaneObserver observer(registry, Handler());
  observer.SetControlConnectionAvailable(true);
  registry.GrantLane(kLane);
  ASSERT_TRUE(registry.Own(kLane, first->GetHandle().raw_value()));
  ASSERT_TRUE(registry.Own(kLane, second->GetHandle().raw_value()));
  automation::LaneStatus status;
  status.lane = kLane;
  status.execution_id = "first";
  status.status = LaneRunStatus::kPaused;
  registry.observers().SetStatus(status);
  auto* old_resume = WaitForButton(first_contents, Action::kResume, true);
  ASSERT_TRUE(old_resume);
  const auto old_window = old_resume->GetWidget()->GetNativeWindow();
  ASSERT_TRUE(ui_test_utils::SendMouseMoveSync(
      old_resume->GetBoundsInScreen().CenterPoint(), old_window));
  ASSERT_TRUE(ui_test_utils::SendMouseEventsSync(
      ui_controls::LEFT, ui_controls::DOWN, old_window));

  auto* controls = ControlsFor(first_contents);
  auto stale = controls->GetButtonCallbackForTesting(Action::kResume);
  registry.observers().SetStatus(status);
  stale.Run();
  auto* next_resume = WaitForButton(first_contents, Action::kResume, true);
  const auto new_window = next_resume
                              ? next_resume->GetWidget()->GetNativeWindow()
                              : gfx::NativeWindow();
  // Release even if the replacement bubble failed to appear.
  ASSERT_TRUE(ui_test_utils::SendMouseEventsSync(ui_controls::LEFT,
                                                 ui_controls::UP, new_window));
  ASSERT_TRUE(next_resume);
  EXPECT_TRUE(requests_.empty());
  stale = controls->GetButtonCallbackForTesting(Action::kResume);
  ASSERT_NO_FATAL_FAILURE(Navigate(first_contents, "/title2.html"));
  stale.Run();
  EXPECT_TRUE(requests_.empty());

  ASSERT_TRUE(WaitForButton(first_contents, Action::kResume, true));
  stale = controls->GetButtonCallbackForTesting(Action::kResume);
  status.execution_id = "replacement";
  registry.observers().SetStatus(status);
  stale.Run();
  EXPECT_TRUE(requests_.empty());

  views::View* fresh = WaitForButton(first_contents, Action::kResume, true);
  ASSERT_NO_FATAL_FAILURE(ClickButton(fresh));
  ASSERT_TRUE(base::test::RunUntil([&] { return !requests_.empty(); }));
  ASSERT_EQ(1u, requests_.size());
  EXPECT_EQ("replacement", requests_[0].execution_id);

  tab_list->ActivateTab(second->GetHandle());
  ASSERT_TRUE(WaitForButton(second_contents, Action::kResume, false));
  EXPECT_FALSE(controls->GetButtonForTesting(Action::kResume));

  observer.SetControlConnectionAvailable(false);
  observer.SetControlConnectionAvailable(true);
  ASSERT_TRUE(WaitForButton(second_contents, Action::kResume, false));
  registry.observers().SetStatus(status);
  ASSERT_TRUE(WaitForButton(second_contents, Action::kResume, true));

  auto revoked = ControlsFor(second_contents)
                     ->GetButtonCallbackForTesting(Action::kResume);
  EXPECT_TRUE(registry.RevokeLane(kLane));
  revoked.Run();
  EXPECT_FALSE(
      ControlsFor(second_contents)->GetButtonForTesting(Action::kResume));
  EXPECT_EQ(1u, requests_.size());
  EXPECT_TRUE(registry.observers().GetStatus(kLane));

  registry.GrantLane(kLane);
  const auto second_key = second->GetHandle().raw_value();
  registry.DropTab(second_key);
  ASSERT_TRUE(registry.Own(kLane, second_key));
  base::RunLoop().RunUntilIdle();
  EXPECT_FALSE(
      ControlsFor(second_contents)->GetButtonForTesting(Action::kResume));
  status.execution_id = "new-grant";
  registry.observers().SetStatus(status);
  EXPECT_TRUE(WaitForButton(second_contents, Action::kResume, true));
}

IN_PROC_BROWSER_TEST_F(AutomationOverlayControlsInteractiveTest,
                       KeepsControlsWhilePrimaryNavigationIsPending) {
  auto* tab = GetTabListInterface()->GetActiveTab();
  auto* contents = tab->GetContents();
  ASSERT_NO_FATAL_FAILURE(Navigate(contents, "/title1.html"));
  const auto original_url = contents->GetLastCommittedURL();

  automation::LaneRegistry registry;
  AutomationOverlayLaneObserver observer(registry, Handler());
  observer.SetControlConnectionAvailable(true);
  registry.GrantLane(kLane);
  ASSERT_TRUE(registry.Own(kLane, tab->GetHandle().raw_value()));
  automation::LaneStatus status;
  status.lane = kLane;
  status.execution_id = "navigating";
  registry.AddConnection(kLane);
  status.status = LaneRunStatus::kRunning;
  registry.observers().SetStatus(status);
  auto* stop = WaitForButton(contents, Action::kStop, true);
  ASSERT_TRUE(stop);

  const auto pending_url =
      embedded_test_server()->GetURL(kPendingNavigationPath);
  content::TestNavigationObserver navigation(contents);
  ASSERT_TRUE(content::ExecJs(
      contents, content::JsReplace("location.href = $1;", pending_url)));
  pending_navigation_->WaitForRequest();
  EXPECT_EQ(original_url, contents->GetLastCommittedURL());

  auto* controls = ControlsFor(contents);
  ASSERT_EQ(stop, controls->GetButtonForTesting(Action::kStop));
  EXPECT_EQ(stop,
            stop->GetWidget()->widget_delegate()->GetInitiallyFocusedView());
  ASSERT_NO_FATAL_FAILURE(ClickButton(stop));
  ASSERT_TRUE(base::test::RunUntil([&] { return !requests_.empty(); }));
  ASSERT_EQ(1u, requests_.size());
  EXPECT_EQ(Action::kStop, requests_[0].action);

  status.status = LaneRunStatus::kPaused;
  registry.observers().SetStatus(status);
  auto* cancel = WaitForButton(contents, Action::kCancel, true);
  ASSERT_TRUE(cancel);
  auto* dialog = cancel->GetWidget()->widget_delegate()->AsDialogDelegate();
  EXPECT_EQ(cancel, dialog->GetInitiallyFocusedView());
  EXPECT_TRUE(dialog->GetDialogClientView()->AcceleratorPressed(
      ui::Accelerator(ui::VKEY_ESCAPE, ui::EF_NONE)));
  EXPECT_EQ(1u, requests_.size());
  ASSERT_TRUE(WaitForButton(contents, Action::kCancel, true));

  auto stale = controls->GetButtonCallbackForTesting(Action::kCancel);
  pending_navigation_->Send("HTTP/1.1 200 OK\r\n"
                            "Content-Type: text/html\r\n\r\n"
                            "<title>New document</title>");
  pending_navigation_->Done();
  navigation.Wait();
  EXPECT_TRUE(navigation.last_navigation_succeeded());
  EXPECT_EQ(pending_url, contents->GetLastCommittedURL());
  stale.Run();
  EXPECT_EQ(1u, requests_.size());
  cancel = WaitForButton(contents, Action::kCancel, true);
  ASSERT_NO_FATAL_FAILURE(ClickButton(cancel));
  ASSERT_TRUE(base::test::RunUntil([&] { return requests_.size() >= 2u; }));
  ASSERT_EQ(2u, requests_.size());
  EXPECT_EQ(Action::kCancel, requests_[1].action);
}

IN_PROC_BROWSER_TEST_F(AutomationOverlayControlsInteractiveTest,
                       RehydratesAfterWebContentsReplacement) {
  auto* tab = GetTabListInterface()->GetActiveTab();
  auto* original = tab->GetContents();
  ASSERT_NO_FATAL_FAILURE(Navigate(original, "/title1.html"));

  automation::LaneRegistry registry;
  AutomationOverlayLaneObserver observer(registry, Handler());
  observer.SetControlConnectionAvailable(true);
  registry.GrantLane(kLane);
  ASSERT_TRUE(registry.Own(kLane, tab->GetHandle().raw_value()));
  automation::LaneStatus status;
  status.lane = kLane;
  status.execution_id = "unchanged";
  status.status = LaneRunStatus::kPaused;
  registry.observers().SetStatus(status);
  ASSERT_TRUE(WaitForButton(original, Action::kResume, true));

  auto stale =
      ControlsFor(original)->GetButtonCallbackForTesting(Action::kResume);
  auto replacement = content::WebContents::Create(
      content::WebContents::CreateParams(original->GetBrowserContext()));
  auto* model = tab->GetBrowserWindowInterface()->GetTabStripModel();
  auto detached = model->DiscardWebContents(original, std::move(replacement));
  ASSERT_EQ(original, detached.get());
  stale.Run();
  EXPECT_TRUE(requests_.empty());

  auto* current = tab->GetContents();
  ASSERT_NE(current, original);
  ASSERT_NO_FATAL_FAILURE(Navigate(current, "/title2.html"));
  // No additional lane status was needed to paint controls on the new page.
  auto* resume = WaitForButton(current, Action::kResume, true);
  ASSERT_NO_FATAL_FAILURE(ClickButton(resume));
  ASSERT_TRUE(base::test::RunUntil([&] { return !requests_.empty(); }));
  ASSERT_EQ(1u, requests_.size());
  EXPECT_EQ("unchanged", requests_[0].execution_id);
}

}  // namespace

}  // namespace magican
