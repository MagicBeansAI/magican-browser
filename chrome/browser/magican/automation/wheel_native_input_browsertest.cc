// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <utility>

#include "base/test/test_future.h"
#include "base/time/time.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/tab_list/tab_list_interface.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "third_party/blink/public/common/input/web_mouse_event.h"
#include "third_party/blink/public/common/input/web_mouse_wheel_event.h"
#include "url/gurl.h"

namespace magican::automation {
namespace {

using WheelNativeInputBrowserTest = InProcessBrowserTest;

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
  ASSERT_TRUE(scroll);
  base::test::TestFuture<AutomationHost::NativeScrollResult> result;
  std::move(scroll).Run(0, 500, result.GetCallback());
  EXPECT_EQ(AutomationHost::NativeScrollResult::kDispatched, result.Get());
  EXPECT_EQ(500, content::EvalJs(contents, "window.scrollObserved"));
  EXPECT_FALSE(devtools->IsAttached());

  auto stale = host.PrepareNativeScroll("lane", key);
  ASSERT_TRUE(stale);
  ASSERT_TRUE(content::NavigateToURL(
      contents, embedded_test_server()->GetURL("/title2.html")));
  base::test::TestFuture<AutomationHost::NativeScrollResult> stale_result;
  std::move(stale).Run(0, 500, stale_result.GetCallback());
  EXPECT_EQ(AutomationHost::NativeScrollResult::kDocumentChanged,
            stale_result.Get());
}

}  // namespace
}  // namespace magican::automation
