// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/lane_registry.h"
#include "chrome/browser/magican/overlay/automation_overlay_controller.h"
#include "chrome/browser/magican/overlay/automation_overlay_lane_observer.h"
#include "chrome/browser/tab_list/tab_list_interface.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "url/gurl.h"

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

class AutomationOverlayBrowserTest : public InProcessBrowserTest {};

IN_PROC_BROWSER_TEST_F(AutomationOverlayBrowserTest, DisplayFollowsDocument) {
  embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
  ASSERT_TRUE(embedded_test_server()->Start());
  content::WebContents* contents =
      GetTabListInterface()->GetActiveTab()->GetContents();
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

  auto prior_command = controller->BeginCommand();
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
  content::WebContents* contents =
      GetTabListInterface()->GetActiveTab()->GetContents();
  ASSERT_TRUE(content::NavigateToURL(contents, GURL("about:blank")));
  auto* controller =
      AutomationOverlayController::GetOrCreateForWebContents(contents);
  controller->Update(mojom::OverlayState::kRunning);
  EXPECT_FALSE(controller->BeginCommand());
  EXPECT_TRUE(WaitForOverlay(contents, false));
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
