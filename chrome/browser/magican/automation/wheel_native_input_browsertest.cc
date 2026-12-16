// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/test/test_future.h"
#include "base/time/time.h"
#include "base/unguessable_token.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/automation/tab_attachment.h"
#include "chrome/browser/magican/wheel/wheel_controller.h"
#include "chrome/browser/tab_list/tab_list_interface.h"
#include "chrome/common/magican/native_control.mojom.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "mojo/public/cpp/bindings/associated_remote.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_provider.h"
#include "third_party/blink/public/common/input/web_mouse_event.h"
#include "third_party/blink/public/common/input/web_mouse_wheel_event.h"
#include "url/gurl.h"

namespace magican::automation {
namespace {

using WheelNativeInputBrowserTest = InProcessBrowserTest;

IN_PROC_BROWSER_TEST_F(WheelNativeInputBrowserTest,
                       HiddenSiblingDoesNotMaskVisibleWheelHold) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tabs = GetTabListInterface();
  auto* first = tabs->GetActiveTab();
  ASSERT_TRUE(first);
  ASSERT_TRUE(content::NavigateToURL(
      first->GetContents(), embedded_test_server()->GetURL("/title1.html")));
  auto* second = tabs->OpenTab(embedded_test_server()->GetURL("/title2.html"),
                               1, /*foreground=*/false);
  ASSERT_TRUE(second);
  ASSERT_TRUE(content::WaitForLoadStop(second->GetContents()));
  ASSERT_EQ(content::Visibility::VISIBLE,
            first->GetContents()->GetVisibility());
  ASSERT_NE(content::Visibility::VISIBLE,
            second->GetContents()->GetVisibility());

  BrowserAutomationHost host;
  host.StartWheel();
  AutomationSession control(
      &host, PeerIdentity::Verified("com.magicbeans.magician"),
      base::BindRepeating([](std::string) { return true; }), base::DoNothing());
  control.OnClientMessage(
      R"({"id":0,"method":"Magican.hello","params":{"protocol":0,"client":"magician","lane":null}})");
  ASSERT_TRUE(host.HasControlConnection());
  host.registry().GrantLane("lane");
  for (auto* tab : {first, second}) {
    auto target = content::DevToolsAgentHost::GetOrCreateFor(tab->GetContents());
    ASSERT_TRUE(target);
    ASSERT_TRUE(host.FindTarget(target->GetId()));
    ASSERT_TRUE(host.registry().Own("lane", tab->GetHandle().raw_value()));
  }
  LaneStatus status;
  status.lane = "lane";
  status.execution_id = "execution";
  status.status = LaneRunStatus::kRunning;
  host.registry().observers().SetStatus(status);
  host.wheel_controller()->TakeWheelOnUserInput(first->GetHandle().raw_value());

  EXPECT_TRUE(host.IsUserDrivingLane("lane", "execution"));
  EXPECT_FALSE(host.IsUserDrivingLane("lane", "older"));
  tabs->ActivateTab(second->GetHandle());
  EXPECT_FALSE(host.IsUserDrivingLane("lane", "execution"));
}

IN_PROC_BROWSER_TEST_F(WheelNativeInputBrowserTest,
                       StampsTheEventAndRefusesStaleDocumentsAndRuns) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab();
  ASSERT_TRUE(tab);
  const TabKey key = tab->GetHandle().raw_value();
  auto* contents = tab->GetContents();
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title1.html")));

  BrowserAutomationHost host;
  host.StartWheel();
  auto devtools = content::DevToolsAgentHost::GetOrCreateFor(contents);
  ASSERT_TRUE(devtools);
  ASSERT_TRUE(host.FindTarget(devtools->GetId()));
  host.registry().GrantLane("lane");
  ASSERT_TRUE(host.registry().Own("lane", key));
  auto* frame = contents->GetPrimaryMainFrame();
  auto reservation = host.PinNativeWheelInput("lane", key, *frame);
  ASSERT_TRUE(reservation);
  EXPECT_FALSE(host.PinNativeWheelInput("other", key, *frame));

  blink::WebMouseEvent click(blink::WebInputEvent::Type::kMouseDown,
                             blink::WebInputEvent::kShiftKey,
                             base::TimeTicks::Now());
  EXPECT_EQ(frame->GetRenderWidgetHost(),
            host.AuthorizeNativeWheelEvent(*reservation, click));
  EXPECT_EQ(
      blink::WebInputEvent::kFromMagican | blink::WebInputEvent::kShiftKey,
      click.GetModifiers());

  blink::WebMouseWheelEvent scroll(blink::WebInputEvent::Type::kMouseWheel,
                                   blink::WebInputEvent::kNoModifiers,
                                   base::TimeTicks::Now());
  EXPECT_EQ(frame->GetRenderWidgetHost(),
            host.AuthorizeNativeWheelEvent(*reservation, scroll));
  EXPECT_EQ(blink::WebInputEvent::kFromMagican, scroll.GetModifiers());

  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title2.html")));
  blink::WebMouseEvent stale(blink::WebInputEvent::Type::kMouseDown,
                             blink::WebInputEvent::kNoModifiers,
                             base::TimeTicks::Now());
  EXPECT_FALSE(host.AuthorizeNativeWheelEvent(*reservation, stale));
  EXPECT_EQ(blink::WebInputEvent::kNoModifiers, stale.GetModifiers());
  auto current =
      host.PinNativeWheelInput("lane", key, *contents->GetPrimaryMainFrame());
  ASSERT_TRUE(current);
  host.registry().RevokeLane("lane");
  EXPECT_FALSE(host.AuthorizeNativeWheelEvent(*current, stale));
}

IN_PROC_BROWSER_TEST_F(WheelNativeInputBrowserTest,
                       ScrollDispatchUsesThePreparedPrimaryDocument) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab();
  ASSERT_TRUE(tab);
  const TabKey key = tab->GetHandle().raw_value();
  auto* contents = tab->GetContents();
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title1.html")));
  ASSERT_TRUE(content::ExecJs(contents, R"(
    document.body.style.height = '5000px';
    window.scrollObserved = new Promise(resolve =>
        window.addEventListener('scroll', () => resolve(Math.round(window.scrollY)),
                                {once: true}));
    void 0;
  )"));

  BrowserAutomationHost host;
  host.StartWheel();
  auto devtools = content::DevToolsAgentHost::GetOrCreateFor(contents);
  ASSERT_TRUE(devtools);
  ASSERT_TRUE(host.FindTarget(devtools->GetId()));
  host.registry().GrantLane("lane");
  ASSERT_TRUE(host.registry().Own("lane", key));
  auto scroll = host.PrepareNativeScroll("lane", key);
  ASSERT_TRUE(scroll.has_value());
  ASSERT_TRUE(
      content::ExecJs(contents, "history.replaceState({}, '', '#prepared')"));
  base::test::TestFuture<AutomationHost::NativeInputResult> result;
  std::move(scroll).value().Run(0, 500, result.GetCallback());
  ASSERT_TRUE(result.Get().has_value());
  EXPECT_EQ(AutomationHost::NativeInputCompletion::kDispatched,
            result.Get().value());
  EXPECT_EQ(500, content::EvalJs(contents, "window.scrollObserved"));
  EXPECT_FALSE(devtools->IsAttached());

  auto stale = host.PrepareNativeScroll("lane", key);
  ASSERT_TRUE(stale.has_value());
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title2.html")));
  base::test::TestFuture<AutomationHost::NativeInputResult> stale_result;
  std::move(stale).value().Run(0, 500, stale_result.GetCallback());
  ASSERT_FALSE(stale_result.Get().has_value());
  EXPECT_EQ(AutomationHost::NativeInputError::kTargetChanged,
            stale_result.Get().error());
}

IN_PROC_BROWSER_TEST_F(WheelNativeInputBrowserTest,
                       TapeButtonUsesTheCurrentActionAndDocument) {
  using Action = AutomationHost::NativeControlAction;
  using PrepareFuture =
      base::test::TestFuture<base::expected<AutomationHost::NativeControl,
                                            AutomationHost::NativeInputError>>;
  using DispatchFuture =
      base::test::TestFuture<AutomationHost::NativeInputResult>;

  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab();
  ASSERT_TRUE(tab);
  const TabKey key = tab->GetHandle().raw_value();
  auto* contents = tab->GetContents();
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title1.html")));
  ASSERT_TRUE(content::ExecJs(contents, R"(
    document.body.innerHTML = `
      <button id="show" type="button" aria-label="Show results">Show</button>
      <input id="typed" value="private owner entry">
      <button id="linked" type="button" aria-labelledby="typed">Linked</button>
    `;
  )"));

  BrowserAutomationHost host;
  host.StartWheel();
  auto devtools = content::DevToolsAgentHost::GetOrCreateFor(contents);
  ASSERT_TRUE(devtools);
  const std::string target = devtools->GetId();
  ASSERT_TRUE(host.FindTarget(target));
  auto& registry = host.registry();
  registry.GrantLane("lane");
  ASSERT_TRUE(registry.Own("lane", key));
  const auto epoch = registry.BindWorkActionReceipts(
      "lane", "execution", /*fresh_grant=*/true, /*tape_enabled=*/true,
      base::BindRepeating([](const base::DictValue&) {}));

  auto dispatch = [&](const char* selector, int64_t receipt) {
    PrepareFuture prepared;
    host.PrepareNativeControl("lane", key, selector, Action::kActivate,
                              prepared.GetCallback());
    auto target_action = prepared.Take();
    ASSERT_TRUE(target_action.has_value());
    LaneCommand command;
    command.lane = "lane";
    command.tab = key;
    command.work_receipt_epoch = epoch;
    command.command_id = receipt;
    command.work_action = "pointer_release";
    ASSERT_TRUE(registry.BeginTapeWorkAction(command, target));
    DispatchFuture outcome;
    std::move(*target_action)
        .Run("", base::TimeTicks::Now() + base::Seconds(2), receipt,
             outcome.GetCallback());
    ASSERT_TRUE(outcome.Get().has_value());
    ASSERT_EQ(*outcome.Get(),
              AutomationHost::NativeInputCompletion::kDispatched);
    EXPECT_FALSE(
        registry.ReadTapeButton("lane", "execution", key, target, receipt));
    registry.SendWorkActionReceipt(command);
  };

  ASSERT_NO_FATAL_FAILURE(dispatch("#show", 7));
  const auto* shown =
      registry.ReadTapeButton("lane", "execution", key, target, 7);
  ASSERT_TRUE(shown);
  EXPECT_EQ(shown->name, "Show results");
  EXPECT_FALSE(registry.ReadTapeButton("lane", "other", key, target, 7));
  EXPECT_FALSE(registry.ReadTapeButton("lane", "execution", key, target, 8));

  ASSERT_NO_FATAL_FAILURE(dispatch("#linked", 8));
  const auto* linked =
      registry.ReadTapeButton("lane", "execution", key, target, 8);
  ASSERT_TRUE(linked);
  EXPECT_FALSE(linked->name.has_value());
  EXPECT_FALSE(registry.ReadTapeButton("lane", "execution", key, target, 7));

  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title2.html")));
  EXPECT_FALSE(registry.ReadTapeButton("lane", "execution", key, target, 8));
}

IN_PROC_BROWSER_TEST_F(WheelNativeInputBrowserTest,
                       PointerReleaseWitnessPrecedesPageHandlers) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab();
  ASSERT_TRUE(tab);
  const TabKey key = tab->GetHandle().raw_value();
  auto* contents = tab->GetContents();
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title1.html")));
  ASSERT_TRUE(content::ExecJs(contents, R"(
    document.body.innerHTML =
      '<div role="button" style="position:fixed;left:0;top:0;width:100px;height:100px">' +
      'Original control</div>';
    document.querySelector('[role=button]').onpointerup = event => {
      if (event.isTrusted)
        event.currentTarget.textContent = 'Changed during release';
    };
  )"));

  BrowserAutomationHost host;
  host.StartWheel();
  auto devtools = content::DevToolsAgentHost::GetOrCreateFor(contents);
  ASSERT_TRUE(devtools);
  const std::string target = devtools->GetId();
  ASSERT_TRUE(host.FindTarget(target));
  auto& registry = host.registry();
  registry.GrantLane("lane");
  ASSERT_TRUE(registry.Own("lane", key));
  LaneCommand command;
  command.lane = "lane";
  command.tab = key;
  command.work_receipt_epoch = registry.BindWorkActionReceipts(
      "lane", "execution", /*fresh_grant=*/true, /*tape_enabled=*/true,
      base::BindRepeating([](const base::DictValue&) {}));
  command.work_action = "pointer_release";
  command.command_id = 17;
  ASSERT_TRUE(registry.BeginTapeWorkAction(command, target));
  const auto token = host.PrepareTapePointerRelease(command);
  ASSERT_FALSE(token.is_empty());

  class InputReplies final : public TabChannelClient {
   public:
    void OnTabMessage(TabChannel*, std::string_view message) override {
      auto reply = base::JSONReader::ReadDict(message, base::JSON_PARSE_RFC);
      if (reply && reply->FindInt("id")) {
        received.SetValue(reply->contains("result"));
      }
    }
    void OnTabClosed(TabChannel*) override {}

    base::test::TestFuture<bool> received;
  } client;
  auto channel = TabAttachment::Create(devtools, &client);
  ASSERT_TRUE(channel);
  channel->Send(R"({"id":1,"method":"Input.dispatchMouseEvent","params":{
    "type":"mousePressed","x":20,"y":20,"button":"left","buttons":1,"clickCount":1
  }})");
  ASSERT_TRUE(client.received.Take());
  channel->SendWithPointerReleaseWitness(
      R"({"id":2,"method":"Input.dispatchMouseEvent","params":{
        "type":"mouseReleased","x":20,"y":20,"button":"left","buttons":0,"clickCount":1
      }})",
      2, token);
  ASSERT_TRUE(client.received.Take());
  EXPECT_EQ(
      "Changed during release",
      content::EvalJs(contents,
                      "document.querySelector('[role=button]').textContent"));

  EXPECT_TRUE(registry
                  .ReadTapePointerRelease("lane", "execution", key, target,
                                          command.command_id)
                  .is_empty());
  registry.SendWorkActionReceipt(command);
  EXPECT_EQ(token, registry.ReadTapePointerRelease("lane", "execution", key,
                                                   target, command.command_id));
  EXPECT_TRUE(registry
                  .ReadTapePointerRelease("lane", "other", key, target,
                                          command.command_id)
                  .is_empty());

  mojo::AssociatedRemote<mojom::NativeControlAgent> agent;
  contents->GetPrimaryMainFrame()
      ->GetRemoteAssociatedInterfaces()
      ->GetInterface(&agent);
  auto take = [&](const base::UnguessableToken& query) {
    base::test::TestFuture<mojom::TapePointerReleaseDescriptionPtr> result;
    agent->TakeTapePointerRelease(query, result.GetCallback());
    return result.Take();
  };
  EXPECT_FALSE(take(base::UnguessableToken::Create()));
  const auto description = take(token);
  ASSERT_TRUE(description);
  EXPECT_EQ("button", description->role);
  EXPECT_EQ("Original control", description->name);
  EXPECT_FALSE(take(token));

  ++command.command_id;
  ASSERT_TRUE(registry.BeginTapeWorkAction(command, target));
  const auto untagged = host.PrepareTapePointerRelease(command);
  ASSERT_FALSE(untagged.is_empty());
  channel->Send(R"({"id":3,"method":"Input.dispatchMouseEvent","params":{
    "type":"mouseReleased","x":20,"y":20,"button":"left","buttons":0,"clickCount":1
  }})");
  ASSERT_TRUE(client.received.Take());
  EXPECT_FALSE(take(untagged));
  EXPECT_TRUE(
      registry.ReadTapePointerRelease("lane", "execution", key, target, 17)
          .is_empty());

  ASSERT_TRUE(content::ExecJs(contents, R"(
    document.body.innerHTML =
      '<input role="button" aria-label="Private owner entry" ' +
      'value="Typed value" style="position:fixed;left:0;top:0;width:100px;height:100px">';
  )"));
  ++command.command_id;
  ASSERT_TRUE(registry.BeginTapeWorkAction(command, target));
  const auto editable = host.PrepareTapePointerRelease(command);
  ASSERT_FALSE(editable.is_empty());
  channel->Send(R"({"id":4,"method":"Input.dispatchMouseEvent","params":{
    "type":"mousePressed","x":20,"y":20,"button":"left","buttons":1,"clickCount":1
  }})");
  ASSERT_TRUE(client.received.Take());
  channel->SendWithPointerReleaseWitness(
      R"({"id":5,"method":"Input.dispatchMouseEvent","params":{
        "type":"mouseReleased","x":20,"y":20,"button":"left","buttons":0,"clickCount":1
      }})",
      5, editable);
  ASSERT_TRUE(client.received.Take());
  const auto editable_description = take(editable);
  EXPECT_FALSE(editable_description && editable_description->name);

  ASSERT_TRUE(content::ExecJs(contents, R"(
    document.body.innerHTML = `
      <div id="capture" role="button"
           style="position:fixed;left:0;top:0;width:100px;height:100px">Drag</div>
      <div id="under-release" role="button"
           style="position:fixed;left:150px;top:0;width:100px;height:100px">Other</div>
    `;
    const capturer = document.querySelector('#capture');
    capturer.onpointerdown = e => capturer.setPointerCapture(e.pointerId);
    capturer.onpointerup = e => { window.releaseRecipient = e.target.id; };
  )"));
  EXPECT_EQ("under-release",
            content::EvalJs(contents, "document.elementFromPoint(180,20).id"));
  ++command.command_id;
  ASSERT_TRUE(registry.BeginTapeWorkAction(command, target));
  const auto captured = host.PrepareTapePointerRelease(command);
  ASSERT_FALSE(captured.is_empty());
  channel->Send(R"({"id":6,"method":"Input.dispatchMouseEvent","params":{
    "type":"mousePressed","x":20,"y":20,"button":"left","buttons":1,"clickCount":1
  }})");
  ASSERT_TRUE(client.received.Take());
  channel->Send(R"({"id":7,"method":"Input.dispatchMouseEvent","params":{
    "type":"mouseMoved","x":180,"y":20,"button":"none","buttons":1
  }})");
  ASSERT_TRUE(client.received.Take());
  channel->SendWithPointerReleaseWitness(
      R"({"id":8,"method":"Input.dispatchMouseEvent","params":{
        "type":"mouseReleased","x":180,"y":20,"button":"left","buttons":0,"clickCount":1
      }})",
      8, captured);
  ASSERT_TRUE(client.received.Take());
  EXPECT_EQ("capture", content::EvalJs(contents, "window.releaseRecipient"));
  EXPECT_FALSE(take(captured));

  // Dirty style before dispatch withholds the name instead of flushing.
  ASSERT_TRUE(content::ExecJs(contents, R"(
    document.body.innerHTML =
      '<button id="dirty" style="position:fixed;left:0;top:0;width:100px;height:100px">Dirty style</button>';
    document.querySelector('#dirty').style.fontWeight = 'bold';
  )"));
  ++command.command_id;
  ASSERT_TRUE(registry.BeginTapeWorkAction(command, target));
  const auto dirty = host.PrepareTapePointerRelease(command);
  ASSERT_FALSE(dirty.is_empty());
  channel->Send(R"({"id":9,"method":"Input.dispatchMouseEvent","params":{
    "type":"mouseReleased","x":20,"y":20,"button":"left","buttons":0,"clickCount":1
  }})");
  ASSERT_TRUE(client.received.Take());
  EXPECT_FALSE(take(dirty));
}

IN_PROC_BROWSER_TEST_F(WheelNativeInputBrowserTest,
                       ActionWitnessesCoverRemainingFamilies) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab();
  ASSERT_TRUE(tab);
  const TabKey key = tab->GetHandle().raw_value();
  auto* contents = tab->GetContents();
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title1.html")));
  ASSERT_TRUE(content::ExecJs(contents, R"(
    document.body.innerHTML =
      '<div style="height:2000px"></div>' +
      '<button id="focused" style="position:fixed;left:0;top:0;width:100px;height:100px">Save draft</button>' +
      '<input id="entry" type="text" style="position:fixed;left:0;top:150px;width:150px">';
  )"));

  BrowserAutomationHost host;
  host.StartWheel();
  auto devtools = content::DevToolsAgentHost::GetOrCreateFor(contents);
  ASSERT_TRUE(devtools);
  const std::string target = devtools->GetId();
  ASSERT_TRUE(host.FindTarget(target));
  auto& registry = host.registry();
  registry.GrantLane("lane");
  ASSERT_TRUE(registry.Own("lane", key));
  LaneCommand command;
  command.lane = "lane";
  command.tab = key;
  command.work_receipt_epoch = registry.BindWorkActionReceipts(
      "lane", "execution", /*fresh_grant=*/true, /*tape_enabled=*/true,
      base::BindRepeating([](const base::DictValue&) {}));

  class InputReplies final : public TabChannelClient {
   public:
    void OnTabMessage(TabChannel*, std::string_view message) override {
      auto reply = base::JSONReader::ReadDict(message, base::JSON_PARSE_RFC);
      if (reply && reply->FindInt("id")) {
        received.SetValue(reply->contains("result"));
      }
    }
    void OnTabClosed(TabChannel*) override {}
    base::test::TestFuture<bool> received;
  } client;
  auto channel = TabAttachment::Create(devtools, &client);
  ASSERT_TRUE(channel);
  mojo::AssociatedRemote<mojom::NativeControlAgent> agent;
  contents->GetPrimaryMainFrame()
      ->GetRemoteAssociatedInterfaces()
      ->GetInterface(&agent);
  auto take = [&](const base::UnguessableToken& query) {
    base::test::TestFuture<mojom::TapePointerReleaseDescriptionPtr> result;
    agent->TakeTapePointerRelease(query, result.GetCallback());
    return result.Take();
  };
  int next_id = 1;
  auto send_input = [&](const std::string& json,
                        const base::UnguessableToken& token) {
    const int id = next_id++;
    channel->SendWithTapeInputWitness(json, id, token);
    EXPECT_TRUE(client.received.Take());
  };

  ASSERT_TRUE(content::ExecJs(contents, "document.querySelector('#focused').focus(); true;"));
  command.work_action = "key";
  command.command_id = 21;
  ASSERT_TRUE(registry.BeginTapeWorkAction(command, target));
  const auto key_token = host.PrepareTapeInputWitness(command);
  ASSERT_FALSE(key_token.is_empty());
  send_input(R"({"id":1,"method":"Input.dispatchKeyEvent","params":{
    "type":"keyDown","key":"Enter","code":"Enter","windowsVirtualKeyCode":13
  }})", key_token);
  const auto key_description = take(key_token);
  ASSERT_TRUE(key_description);
  EXPECT_EQ("button", key_description->role);
  EXPECT_FALSE(key_description->name.has_value());

  command.work_action = "scroll";
  command.command_id = 22;
  ASSERT_TRUE(registry.BeginTapeWorkAction(command, target));
  const auto wheel_token = host.PrepareTapeInputWitness(command);
  ASSERT_FALSE(wheel_token.is_empty());
  send_input(R"({"id":2,"method":"Input.dispatchMouseEvent","params":{
    "type":"mouseWheel","x":50,"y":50,"deltaX":0,"deltaY":120
  }})", wheel_token);
  const auto wheel_description = take(wheel_token);
  // An offset change is not yet tied to this exact wheel sequence.
  EXPECT_FALSE(wheel_description);

  command.work_action = "touch";
  command.command_id = 23;
  ASSERT_TRUE(registry.BeginTapeWorkAction(command, target));
  const auto touch_token = host.PrepareTapeInputWitness(command);
  ASSERT_FALSE(touch_token.is_empty());
  ++next_id;  // The un-witnessed touchStart also consumes protocol id 3.
  channel->Send(R"({"id":3,"method":"Input.dispatchTouchEvent","params":{
    "type":"touchStart","touchPoints":[{"x":20,"y":20,"id":1}]
  }})");
  ASSERT_TRUE(client.received.Take());
  send_input(R"({"id":4,"method":"Input.dispatchTouchEvent","params":{
    "type":"touchEnd","touchPoints":[]
  }})", touch_token);
  const auto touch_description = take(touch_token);
  ASSERT_TRUE(touch_description);
  EXPECT_EQ("button", touch_description->role);

  ASSERT_TRUE(content::ExecJs(contents, "document.querySelector('#entry').focus(); true;"));
  command.work_action = "type";
  command.command_id = 24;
  ASSERT_TRUE(registry.BeginTapeWorkAction(command, target));
  const auto type_token = host.PrepareTapeInputWitness(command);
  ASSERT_FALSE(type_token.is_empty());
  send_input(R"({"id":5,"method":"Input.insertText","params":{
    "text":"hello"
  }})", type_token);
  EXPECT_FALSE(take(type_token));
  EXPECT_EQ("hello", content::EvalJs(contents, "document.querySelector('#entry').value"));

  // A successful no-op and a page-cancelled insertion cannot attest an edit.
  command.command_id = 124;
  ASSERT_TRUE(registry.BeginTapeWorkAction(command, target));
  const auto empty_token = host.PrepareTapeInputWitness(command);
  ASSERT_FALSE(empty_token.is_empty());
  send_input(R"({"id":6,"method":"Input.insertText","params":{"text":""}})", empty_token);
  EXPECT_FALSE(take(empty_token));
  ASSERT_TRUE(content::ExecJs(contents,
      "document.querySelector('#entry').addEventListener('beforeinput', e => e.preventDefault());"));
  command.command_id = 125;
  ASSERT_TRUE(registry.BeginTapeWorkAction(command, target));
  const auto cancelled_token = host.PrepareTapeInputWitness(command);
  ASSERT_FALSE(cancelled_token.is_empty());
  send_input(R"({"id":7,"method":"Input.insertText","params":{"text":"blocked"}})", cancelled_token);
  EXPECT_FALSE(take(cancelled_token));
  EXPECT_EQ("hello", content::EvalJs(contents, "document.querySelector('#entry').value"));

  command.work_action = "capture";
  command.command_id = 25;
  ASSERT_TRUE(registry.BeginTapeWorkAction(command, target));
  host.PrepareTapeDocumentWitness(command);
  host.ConfirmTapeDocumentWitness(command);
  registry.SendWorkActionReceipt(command);
  const auto* captured_doc =
      registry.ReadTapeWitness("lane", "execution", key, target, 25);
  ASSERT_TRUE(captured_doc);
  EXPECT_EQ("document", captured_doc->role);
  EXPECT_FALSE(captured_doc->name.has_value());

  const GURL destination = embedded_test_server()->GetURL("/title2.html");
  command.work_action = "navigate";
  command.method = "Page.navigate";
  command.command_id = 26;
  ASSERT_TRUE(registry.BeginTapeWorkAction(command, target));
  host.PrepareTapeNavigation(command, destination);
  host.ConfirmTapeNavigation(command, std::nullopt,
                             /*require_loader_id=*/true);
  EXPECT_FALSE(registry.ReadTapeWitness("lane", "execution", key, target, 26));
  const std::string nav_request =
      R"({"id":6,"method":"Page.navigate","params":{"url":")" +
      destination.spec() + R"("}})";
  channel->Send(nav_request);
  ASSERT_TRUE(client.received.Take());
  ASSERT_TRUE(contents->GetPrimaryMainFrame()->GetLastCommittedURL() ==
              destination);
  // Page.navigate without its loaderId fails closed.
  host.ConfirmTapeNavigation(command, std::nullopt,
                             /*require_loader_id=*/true);
  EXPECT_FALSE(registry.ReadTapeWitness("lane", "execution", key, target, 26));

  const GURL reloaded = embedded_test_server()->GetURL("/title1.html");
  command.method = "Page.reload";
  command.command_id = 27;
  ASSERT_TRUE(registry.BeginTapeWorkAction(command, target));
  host.PrepareTapeNavigation(command, GURL());
  channel->Send(R"({"id":7,"method":"Page.reload","params":{}})");
  ASSERT_TRUE(client.received.Take());
  ASSERT_TRUE(contents->GetPrimaryMainFrame()->GetLastCommittedURL() ==
              reloaded);
  host.ConfirmTapeNavigation(command, std::nullopt,
                             /*require_loader_id=*/false);
  registry.SendWorkActionReceipt(command);
  const auto* nav_doc =
      registry.ReadTapeWitness("lane", "execution", key, target, 27);
  ASSERT_TRUE(nav_doc);
  EXPECT_EQ("document", nav_doc->role);
}

IN_PROC_BROWSER_TEST_F(WheelNativeInputBrowserTest,
                       ControlDispatchUsesTheExactPreparedElement) {
  using Action = AutomationHost::NativeControlAction;
  using Error = AutomationHost::NativeInputError;
  using Completion = AutomationHost::NativeInputCompletion;
  using PrepareFuture = base::test::TestFuture<
      base::expected<AutomationHost::NativeControl, Error>>;
  using DispatchFuture =
      base::test::TestFuture<AutomationHost::NativeInputResult>;

  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab();
  ASSERT_TRUE(tab);
  const TabKey key = tab->GetHandle().raw_value();
  auto* contents = tab->GetContents();
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title1.html")));
  ASSERT_TRUE(content::ExecJs(contents, R"(
    document.body.innerHTML = `
      <button id="button" type="button">Activate</button>
      <form><input id="text"></form>
      <form><input id="login"><input id="password" type="password"></form>
      <div data-private><textarea id="private"></textarea></div>
      <form><input id="protected-name" name="api_key"></form>
      <div data-sensitive><button id="sensitive" type="button">Private</button></div>
      <form><input id="duplicate"><input id="duplicate"></form>
    `;
    window.clicks = 0;
    window.trusted = false;
    window.edits = 0;
    document.querySelector('#button').addEventListener('click', event => {
      window.clicks++;
      window.trusted = event.isTrusted;
      history.pushState({}, '', '#activated');
    });
    document.querySelector('#text').addEventListener('input', () => window.edits++);
  )"));

  BrowserAutomationHost host;
  host.StartWheel();
  ASSERT_TRUE(host.HasNativeControls());
  auto devtools = content::DevToolsAgentHost::GetOrCreateFor(contents);
  ASSERT_TRUE(devtools);
  ASSERT_TRUE(host.FindTarget(devtools->GetId()));
  host.registry().GrantLane("lane");
  ASSERT_TRUE(host.registry().Own("lane", key));

  auto prepare = [&](const char* selector, Action action) {
    PrepareFuture result;
    host.PrepareNativeControl("lane", key, selector, action,
                              result.GetCallback());
    return result.Take();
  };
  auto dispatch = [](AutomationHost::NativeControl run, std::string text = {}) {
    DispatchFuture result;
    std::move(run).Run(std::move(text),
                       base::TimeTicks::Now() + base::Seconds(2), std::nullopt,
                       result.GetCallback());
    return result.Take();
  };

  auto focus = prepare("#text", Action::kFocus);
  ASSERT_TRUE(focus.has_value());
  EXPECT_TRUE(dispatch(std::move(focus).value()).has_value());
  EXPECT_EQ("text", content::EvalJs(contents, "document.activeElement.id"));

  auto edit = prepare("#text", Action::kEdit);
  ASSERT_TRUE(edit.has_value());
  EXPECT_TRUE(dispatch(std::move(edit).value(), "plain text").has_value());
  EXPECT_EQ("plain text",
            content::EvalJs(contents, "document.querySelector('#text').value"));
  EXPECT_EQ(1, content::EvalJs(contents, "window.edits"));

  auto activate = prepare("#button", Action::kActivate);
  ASSERT_TRUE(activate.has_value());
  auto activated = dispatch(std::move(activate).value());
  ASSERT_TRUE(activated.has_value());
  EXPECT_EQ(Completion::kDispatched, activated.value());
  EXPECT_EQ("#activated", content::EvalJs(contents, "location.hash"));
  EXPECT_EQ(1, content::EvalJs(contents, "window.clicks"));
  EXPECT_EQ(true, content::EvalJs(contents, "window.trusted"));
  EXPECT_FALSE(devtools->IsAttached());

  for (const char* selector :
       {"#password", "#login", "#private", "#duplicate", "#protected-name"}) {
    auto rejected = prepare(selector, Action::kEdit);
    ASSERT_FALSE(rejected.has_value());
    EXPECT_EQ(Error::kUnavailable, rejected.error());
  }

  auto sensitive = prepare("#sensitive", Action::kActivate);
  ASSERT_FALSE(sensitive.has_value());
  EXPECT_EQ(Error::kUnavailable, sensitive.error());

  auto stale = prepare("#button", Action::kActivate);
  ASSERT_TRUE(stale.has_value());
  ASSERT_TRUE(content::ExecJs(contents, R"(
    const old = document.querySelector('#button');
    const replacement = old.cloneNode(true);
    replacement.addEventListener('click', () => window.clicks++);
    old.replaceWith(replacement);
  )"));
  auto stale_result = dispatch(std::move(stale).value());
  ASSERT_FALSE(stale_result.has_value());
  EXPECT_EQ(Error::kTargetChanged, stale_result.error());
  EXPECT_EQ(1, content::EvalJs(contents, "window.clicks"));

  auto covered = prepare("#button", Action::kActivate);
  ASSERT_TRUE(covered.has_value());
  ASSERT_TRUE(content::ExecJs(contents, R"(
    const cover = document.createElement('div');
    cover.id = 'cover';
    cover.style = 'position:fixed; inset:0; z-index:100';
    document.body.appendChild(cover);
  )"));
  auto covered_result = dispatch(std::move(covered).value());
  ASSERT_FALSE(covered_result.has_value());
  EXPECT_EQ(Error::kTargetChanged, covered_result.error());
  ASSERT_TRUE(
      content::ExecJs(contents, "document.querySelector('#cover').remove()"));

  auto held = prepare("#button", Action::kActivate);
  ASSERT_TRUE(held.has_value());
  host.registry().SetControl(key, Control::kUser);
  auto held_result = dispatch(std::move(held).value());
  ASSERT_FALSE(held_result.has_value());
  EXPECT_EQ(Error::kUnderUserControl, held_result.error());
  auto held_prepare = prepare("#button", Action::kActivate);
  ASSERT_FALSE(held_prepare.has_value());
  EXPECT_EQ(Error::kUnderUserControl, held_prepare.error());
  EXPECT_EQ(1, content::EvalJs(contents, "window.clicks"));
  host.registry().SetControl(key, Control::kAgent);

  auto navigated = prepare("#button", Action::kActivate);
  ASSERT_TRUE(navigated.has_value());
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title2.html")));
  auto navigated_result = dispatch(std::move(navigated).value());
  ASSERT_FALSE(navigated_result.has_value());
  EXPECT_EQ(Error::kTargetChanged, navigated_result.error());
}

IN_PROC_BROWSER_TEST_F(WheelNativeInputBrowserTest,
                       PagePaymentRequiresVisibleTextBeforeClick) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* contents = GetTabListInterface()->GetActiveTab()->GetContents();
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title1.html")));
  ASSERT_TRUE(content::ExecJs(contents, R"(
    document.body.innerHTML = `
      <style>
        [itemprop] {
          color: black;
          background-color: white;
          position: relative;
          z-index: 0;
        }
      </style>
      <div itemscope itemtype="https://schema.org/Order">
        <div id="price" itemprop="price">12.34</div>
        <div itemprop="priceCurrency">USD</div>
        <div itemprop="seller">Studio Supply</div>
        <div itemprop="orderNumber">order-29</div>
        <button id="pay" type="button">Pay now</button>
      </div>`;
    window.paymentClicks = 0;
    document.querySelector('#pay').onclick = () => ++window.paymentClicks;
  )"));

  mojo::AssociatedRemote<mojom::NativeControlAgent> agent;
  contents->GetPrimaryMainFrame()
      ->GetRemoteAssociatedInterfaces()
      ->GetInterface(&agent);
  const auto prepare = [&] {
    base::test::TestFuture<mojom::NativeControlTargetPtr,
                           mojom::NativePagePaymentTermsPtr>
        reply;
    agent->PreparePagePayment("#pay", reply.GetCallback());
    return reply.Take();
  };
  const auto commit = [&](mojom::NativeControlTargetPtr target,
                          mojom::NativePagePaymentTermsPtr terms) {
    base::test::TestFuture<mojom::NativeControlDispatch,
                           std::optional<base::UnguessableToken>>
        reply;
    agent->CommitPagePayment(std::move(target), std::move(terms),
                             base::TimeTicks::Now() + base::Seconds(2),
                             reply.GetCallback<
                                 mojom::NativeControlDispatch,
                                 const std::optional<base::UnguessableToken>&>());
    return reply.Take();
  };

  {
    auto [target, terms] = prepare();
    ASSERT_TRUE(target && terms);
    EXPECT_EQ("1234", terms->amount_minor);
    EXPECT_EQ("USD", terms->currency);
    EXPECT_EQ("Studio Supply", terms->payee);
  }

  ASSERT_TRUE(content::ExecJs(contents, R"(
    document.querySelector('#price').style.cssText =
      'color: white; background-color: black';
  )"));
  {
    auto [target, terms] = prepare();
    ASSERT_TRUE(target && terms);
    EXPECT_EQ("1234", terms->amount_minor);
  }

  for (const char* style : {
           "color: rgba(0, 0, 0, 0)",
           "color: oklch(0.5 0 0 / 0)",
           "-webkit-text-fill-color: color(srgb 0 0 0 / 0)",
           "content-visibility: hidden",
           "filter: opacity(0)",
           "color: white",
           "-webkit-text-fill-color: white",
           "color: #aaa",
           "background-color: transparent",
           "background-image: linear-gradient(white, white)",
           "z-index: auto",
           "text-indent: -99999px",
           "position: fixed; top: 8px; left: calc(100vw - 45px); "
           "width: 40px; text-indent: 29px",
       }) {
    SCOPED_TRACE(style);
    ASSERT_TRUE(content::ExecJs(
        contents,
        content::JsReplace(
            "document.querySelector('#price').style.cssText = $1;", style)));
    auto [target, terms] = prepare();
    EXPECT_FALSE(target);
    EXPECT_FALSE(terms);
  }

  ASSERT_TRUE(content::ExecJs(
      contents, "document.querySelector('#price').removeAttribute('style');"));
  auto [target, terms] = prepare();
  ASSERT_TRUE(target && terms);
  ASSERT_TRUE(content::ExecJs(contents, R"(
    const price = document.querySelector('#price').firstChild;
    const range = document.createRange();
    range.selectNodeContents(price);
    const r = range.getBoundingClientRect();
    const cover = document.createElement('div');
    cover.id = 'price-cover';
    cover.style.cssText =
      'position: fixed; background: white; z-index: 100; pointer-events: none;';
    cover.style.left = (r.left + r.width / 2) + 'px';
    cover.style.top = r.top + 'px';
    cover.style.width = (r.width / 2) + 'px';
    cover.style.height = r.height + 'px';
    document.body.append(cover);
  )"));
  EXPECT_EQ(mojom::NativeControlDispatch::kRejected,
            std::get<0>(commit(std::move(target), std::move(terms))));
  EXPECT_EQ(0, content::EvalJs(contents, "window.paymentClicks"));

  ASSERT_TRUE(content::ExecJs(
      contents, "document.querySelector('#price-cover').remove();"));
  auto [new_target, new_terms] = prepare();
  ASSERT_TRUE(new_target && new_terms);
  ASSERT_TRUE(content::ExecJs(contents, R"(
    document.querySelector('#price').style.color = 'oklch(0.5 0 0 / 0)';
  )"));
  EXPECT_EQ(mojom::NativeControlDispatch::kRejected,
            std::get<0>(commit(std::move(new_target), std::move(new_terms))));
  EXPECT_EQ(0, content::EvalJs(contents, "window.paymentClicks"));

  ASSERT_TRUE(content::ExecJs(
      contents, "document.querySelector('#price').removeAttribute('style');"));
  auto [contrast_target, contrast_terms] = prepare();
  ASSERT_TRUE(contrast_target && contrast_terms);
  ASSERT_TRUE(content::ExecJs(
      contents, "document.querySelector('#price').style.color = 'white';"));
  EXPECT_EQ(mojom::NativeControlDispatch::kRejected,
            std::get<0>(commit(std::move(contrast_target), std::move(contrast_terms))));
  EXPECT_EQ(0, content::EvalJs(contents, "window.paymentClicks"));

  ASSERT_TRUE(content::ExecJs(
      contents, "document.querySelector('#price').removeAttribute('style');"));
  auto [replaced_target, replaced_terms] = prepare();
  ASSERT_TRUE(replaced_target && replaced_terms);
  ASSERT_TRUE(content::ExecJs(contents, R"(
    const pay = document.querySelector('#pay');
    const replacement = pay.cloneNode(true);
    replacement.onclick = () => ++window.paymentClicks;
    pay.replaceWith(replacement);
  )"));
  EXPECT_EQ(mojom::NativeControlDispatch::kRejected,
            std::get<0>(commit(std::move(replaced_target), std::move(replaced_terms))));
  EXPECT_EQ(0, content::EvalJs(contents, "window.paymentClicks"));

  ASSERT_TRUE(content::ExecJs(contents, R"(
    const invoice = document.createElement('div');
    invoice.setAttribute('itemprop', 'partOfInvoice');
    invoice.setAttribute('itemscope', '');
    invoice.setAttribute('itemtype', 'https://schema.org/Invoice');
    const paymentStatus = document.createElement('div');
    paymentStatus.setAttribute('itemprop', 'paymentStatus');
    invoice.append(paymentStatus);
    document.querySelector('#price').parentElement.append(invoice);
    window.paymentStatus = paymentStatus;
    document.querySelector('#pay').onclick = () => {
      ++window.paymentClicks;
      if (window.nextPaymentStatus) {
        window.paymentStatus.textContent = window.nextPaymentStatus;
      }
    };
  )"));
  for (const auto& [label, outcome] : {
           std::pair("Payment complete",
                     mojom::NativePagePaymentOutcome::kPageReportedPaid),
           std::pair("Payment declined",
                     mojom::NativePagePaymentOutcome::kPageReportedDeclined),
           std::pair("Payment pending",
                     mojom::NativePagePaymentOutcome::kUnknown),
       }) {
    SCOPED_TRACE(label);
    ASSERT_TRUE(content::ExecJs(contents, content::JsReplace(R"(
      window.paymentStatus.textContent = 'Payment due';
      window.nextPaymentStatus = $1;
    )", label)));
    auto [result_target, result_terms] = prepare();
    ASSERT_TRUE(result_target && result_terms);
    auto [dispatch, token] = commit(std::move(result_target), std::move(result_terms));
    ASSERT_EQ(mojom::NativeControlDispatch::kDispatched, dispatch);
    ASSERT_TRUE(token);
    base::test::TestFuture<mojom::NativePagePaymentOutcome> result;
    agent->ReadPagePaymentResult(*token, result.GetCallback());
    EXPECT_EQ(outcome, result.Take());
    agent->ReadPagePaymentResult(*token, result.GetCallback());
    EXPECT_EQ(mojom::NativePagePaymentOutcome::kUnknown, result.Take());
  }
  EXPECT_EQ(3, content::EvalJs(contents, "window.paymentClicks"));

  // A pre-existing terminal result cannot serve as proof for the new click.
  ASSERT_TRUE(content::ExecJs(contents, R"(
    window.paymentStatus.textContent = 'Payment complete';
    window.nextPaymentStatus = null;
  )"));
  auto [stale_target, stale_terms] = prepare();
  ASSERT_TRUE(stale_target && stale_terms);
  auto [dispatch, token] = commit(std::move(stale_target), std::move(stale_terms));
  EXPECT_EQ(mojom::NativeControlDispatch::kDispatched, dispatch);
  EXPECT_FALSE(token);
  EXPECT_EQ(4, content::EvalJs(contents, "window.paymentClicks"));

  // Each competing property appears only after the one click. A token list
  // must still participate in the result reader's ambiguity checks.
  int expected_clicks = 4;
  for (const auto& [property, text, in_invoice] : {
           std::tuple("other\tpaymentStatus", "Payment declined", true),
           std::tuple("other\nreferencesOrder", "order-30", true),
           std::tuple("other partOfInvoice", "Another invoice", false),
           std::tuple("orderNumber other", "order-30", false),
       }) {
    SCOPED_TRACE(property);
    ASSERT_TRUE(content::ExecJs(contents, content::JsReplace(R"(
      document.querySelector('#competing-property')?.remove();
      window.paymentStatus.textContent = 'Payment due';
      document.querySelector('#pay').onclick = () => {
        ++window.paymentClicks;
        window.paymentStatus.textContent = 'Payment complete';
        const invoice = window.paymentStatus.parentElement;
        const competing = document.createElement('div');
        competing.id = 'competing-property';
        competing.setAttribute('itemprop', $1);
        competing.textContent = $2;
        ($3 ? invoice : invoice.parentElement).append(competing);
      };
    )", property, text, in_invoice)));
    auto [ambiguous_target, ambiguous_terms] = prepare();
    ASSERT_TRUE(ambiguous_target && ambiguous_terms);
    auto [ambiguous_dispatch, ambiguous_token] =
        commit(std::move(ambiguous_target), std::move(ambiguous_terms));
    ASSERT_EQ(mojom::NativeControlDispatch::kDispatched, ambiguous_dispatch);
    ASSERT_TRUE(ambiguous_token);
    base::test::TestFuture<mojom::NativePagePaymentOutcome> result;
    agent->ReadPagePaymentResult(*ambiguous_token, result.GetCallback());
    EXPECT_EQ(mojom::NativePagePaymentOutcome::kUnknown, result.Take());
    EXPECT_EQ(++expected_clicks, content::EvalJs(contents, "window.paymentClicks"));
  }
}

}  // namespace
}  // namespace magican::automation
