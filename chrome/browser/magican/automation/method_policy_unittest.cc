// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/method_policy.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::automation {
namespace {

TEST(MagicanMethodPolicyTest, BrowserCloseIsDenied) {
  // DM1 (cdp_proxy.rs:1586).
  EXPECT_EQ(BrowserLevelAction::kDenied, ClassifyBrowserLevel("Browser.close"));
}

TEST(MagicanMethodPolicyTest, SessionlessUnknownMethodsAreDenied) {
  // T9, T11.
  for (const char* method :
       {"Browser.setDownloadBehavior", "Browser.grantPermissions",
        "Browser.getWindowForTarget", "SystemInfo.getInfo",
        "Storage.getCookies", "Target.createBrowserContext",
        "Runtime.evaluate", "Browser.crash"}) {
    EXPECT_EQ(BrowserLevelAction::kDenied, ClassifyBrowserLevel(method))
        << method;
  }
}

// Cookie scope B2: wiping every cookie the user has is never allowed.
TEST(MagicanMethodPolicyTest, CookieWipesAreDenied) {
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Network.clearBrowserCookies"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Storage.clearCookies"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Network.clearBrowserCache"));
  EXPECT_EQ(SessionAction::kForward,
            ClassifySessionMethod("Network.getAllCookies"));
}

// Cutover gap 1: proof that a tracked target id's handle died.
TEST(MagicanMethodPolicyTest, ClosedTabMethodsAreBrowserLevel) {
  EXPECT_EQ(BrowserLevelAction::kClosedTabs,
            ClassifyBrowserLevel("Magican.closedTabs"));
  EXPECT_EQ(BrowserLevelAction::kPinClosedTab,
            ClassifyBrowserLevel("Magican.pinClosedTab"));
  EXPECT_EQ(BrowserLevelAction::kUnpinClosedTab,
            ClassifyBrowserLevel("Magican.unpinClosedTab"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Magican.closedTabs"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Magican.pinClosedTab"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Magican.unpinClosedTab"));
}

// P1-menus: contract v1 addition.
TEST(MagicanMethodPolicyTest, ContextualAssistIsBrowserLevel) {
  EXPECT_EQ(BrowserLevelAction::kProbeContextualAssist,
            ClassifyBrowserLevel("Magican.probeContextualAssist"));
  EXPECT_EQ(BrowserLevelAction::kCaptureContextualAssistTab,
            ClassifyBrowserLevel("Magican.captureContextualAssistTab"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Magican.probeContextualAssist"));
}

// P1-signals: contract v1.1 §14.
TEST(MagicanMethodPolicyTest, WhatsAppRingIsBrowserLevel) {
  EXPECT_EQ(BrowserLevelAction::kSetWhatsAppRing,
            ClassifyBrowserLevel("Magican.setWhatsAppRing"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Magican.setWhatsAppRing"));
}

// Profile sync's local hub endpoint.
TEST(MagicanMethodPolicyTest, SyncEndpointIsBrowserLevel) {
  EXPECT_EQ(BrowserLevelAction::kSetSyncEndpoint,
            ClassifyBrowserLevel("Magican.setSyncEndpoint"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Magican.setSyncEndpoint"));
}

TEST(MagicanMethodPolicyTest, AppTapeControlHasNoTabSessionRoute) {
  EXPECT_EQ(BrowserLevelAction::kPrepareAppTapePlayback,
            ClassifyBrowserLevel("Magican.prepareAppTapePlayback"));
  EXPECT_EQ(BrowserLevelAction::kCommitAppTapePlayback,
            ClassifyBrowserLevel("Magican.commitAppTapePlayback"));
  EXPECT_EQ(BrowserLevelAction::kPermitAppTapePlaybackRequest,
            ClassifyBrowserLevel("Magican.permitAppTapePlaybackRequest"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Magican.prepareAppTapePlayback"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Magican.commitAppTapePlayback"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Magican.permitAppTapePlaybackRequest"));
}

TEST(MagicanMethodPolicyTest, LaneGrantsAreBrowserLevel) {
  EXPECT_EQ(BrowserLevelAction::kGrantLane,
            ClassifyBrowserLevel("Magican.grantLane"));
  EXPECT_EQ(BrowserLevelAction::kRevokeLane,
            ClassifyBrowserLevel("Magican.revokeLane"));
  EXPECT_EQ(BrowserLevelAction::kGrantFill,
            ClassifyBrowserLevel("Magican.grantFill"));
  // Retired in P5-5 (3 Dec): no longer a method.
  EXPECT_EQ(BrowserLevelAction::kDenied,
            ClassifyBrowserLevel("Magican.grantUnscoped"));
  EXPECT_EQ(BrowserLevelAction::kSetLaneStatus,
            ClassifyBrowserLevel("Magican.setLaneStatus"));
  EXPECT_EQ(BrowserLevelAction::kBindTab,
            ClassifyBrowserLevel("Magican.bindTab"));
  EXPECT_EQ(BrowserLevelAction::kObserveLane,
            ClassifyBrowserLevel("Magican.observeLane"));
  // Never on a tab session.
  EXPECT_EQ(SessionAction::kDenied, ClassifySessionMethod("Magican.grantLane"));
}

TEST(MagicanMethodPolicyTest, TargetEmulationIsHandled) {
  EXPECT_EQ(BrowserLevelAction::kHello, ClassifyBrowserLevel("Magican.hello"));
  EXPECT_EQ(BrowserLevelAction::kGetVersion,
            ClassifyBrowserLevel("Browser.getVersion"));
  EXPECT_EQ(BrowserLevelAction::kNoop,
            ClassifyBrowserLevel("Target.setDiscoverTargets"));
  EXPECT_EQ(BrowserLevelAction::kNoop,
            ClassifyBrowserLevel("Target.setAutoAttach"));
  EXPECT_EQ(BrowserLevelAction::kGetTargets,
            ClassifyBrowserLevel("Target.getTargets"));
  EXPECT_EQ(BrowserLevelAction::kCreateTarget,
            ClassifyBrowserLevel("Target.createTarget"));
  EXPECT_EQ(BrowserLevelAction::kAttachToTarget,
            ClassifyBrowserLevel("Target.attachToTarget"));
  EXPECT_EQ(BrowserLevelAction::kDetachFromTarget,
            ClassifyBrowserLevel("Target.detachFromTarget"));
  EXPECT_EQ(BrowserLevelAction::kCloseTarget,
            ClassifyBrowserLevel("Target.closeTarget"));
}

TEST(MagicanMethodPolicyTest, AutomationOverrideIsDeniedOnSessions) {
  // DM4: navigator.webdriver must never be set.
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Emulation.setAutomationOverride"));
}

TEST(MagicanMethodPolicyTest, RendererCrashIsDenied) {
  EXPECT_EQ(SessionAction::kDenied, ClassifySessionMethod("Page.crash"));
  EXPECT_EQ(BrowserLevelAction::kDenied, ClassifyBrowserLevel("Page.crash"));
}

// A lane must not make a tab ignore the user's input.
TEST(MagicanMethodPolicyTest, IgnoringInputIsDenied) {
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Input.setIgnoreInputEvents"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Overlay.setInspectMode"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Page.waitForDebugger"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Emulation.setCPUThrottlingRate"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Input.setInterceptDrags"));
}

TEST(MagicanMethodPolicyTest, BrowserMethodsAreDeniedOnSessions) {
  EXPECT_EQ(SessionAction::kDenied, ClassifySessionMethod("Browser.close"));
  EXPECT_EQ(SessionAction::kDenied, ClassifySessionMethod("Magican.hello"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Target.createTarget"));
  EXPECT_EQ(SessionAction::kDenied,
            ClassifySessionMethod("Page.setDownloadBehavior"));
}

TEST(MagicanMethodPolicyTest, PageSessionAutoAttachIsNoop) {
  // T2: agent-browser sends waitForDebuggerOnStart:true on page sessions.
  EXPECT_EQ(SessionAction::kNoop,
            ClassifySessionMethod("Target.setAutoAttach"));
}

TEST(MagicanMethodPolicyTest, OrdinaryPageMethodsAreForwarded) {
  for (const char* method :
       {"Page.enable", "Runtime.evaluate", "DOM.getDocument",
        "Input.insertText", "Network.getResponseBody", "Page.navigate",
        "Page.getFrameTree", "Page.createIsolatedWorld",
        "Runtime.callFunctionOn", "Target.getTargetInfo"}) {
    EXPECT_EQ(SessionAction::kForward, ClassifySessionMethod(method))
        << method;
  }
}

TEST(MagicanMethodPolicyTest, UserControlRefusesEvaluateNavigateDomWrites) {
  // G3.
  for (const char* method :
       {"Runtime.evaluate", "Runtime.callFunctionOn", "Page.navigate",
        "Page.reload", "Page.navigateToHistoryEntry", "DOM.setAttributeValue",
        "DOM.setOuterHTML", "DOM.setFileInputFiles", "DOM.focus",
        "Input.dispatchMouseEvent", "Input.insertText"}) {
    EXPECT_FALSE(IsAllowedUnderUserControl(method)) << method;
  }
}

TEST(MagicanMethodPolicyTest, UserControlAllowsReads) {
  for (const char* method :
       {"Page.captureScreenshot", "DOM.getDocument",
        "DOMSnapshot.captureSnapshot", "Accessibility.getFullAXTree",
        "Page.getFrameTree"}) {
    EXPECT_TRUE(IsAllowedUnderUserControl(method)) << method;
  }
}

TEST(MagicanMethodPolicyTest, FloodProneEventsAreDropped) {
  EXPECT_TRUE(IsFloodProneEvent("DOM.childNodeInserted"));
  EXPECT_TRUE(IsFloodProneEvent("CSS.styleSheetChanged"));
  EXPECT_FALSE(IsFloodProneEvent("Page.loadEventFired"));
  EXPECT_FALSE(IsFloodProneEvent("DOM.documentUpdated"));
}

}  // namespace
}  // namespace magican::automation
