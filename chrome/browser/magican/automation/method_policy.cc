// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/method_policy.h"

#include "base/containers/fixed_flat_map.h"
#include "base/containers/fixed_flat_set.h"
#include "base/strings/string_util.h"

namespace magican::automation {

namespace {

constexpr auto kBrowserLevel =
    base::MakeFixedFlatMap<std::string_view, BrowserLevelAction>({
        {"Magican.hello", BrowserLevelAction::kHello},
        {"Magican.closeLane", BrowserLevelAction::kCloseLane},
        {"Magican.closedTabs", BrowserLevelAction::kClosedTabs},
        {"Magican.pinClosedTab", BrowserLevelAction::kPinClosedTab},
        {"Magican.unpinClosedTab", BrowserLevelAction::kUnpinClosedTab},
        // Lane authority C: Magician only (contract v1 draft).
        {"Magican.grantFill", BrowserLevelAction::kGrantFill},
        {"Magican.grantLane", BrowserLevelAction::kGrantLane},
        {"Magican.revokeLane", BrowserLevelAction::kRevokeLane},
        // Contract v1 §4.5: the run's state, pushed by Magician.
        {"Magican.setLaneStatus", BrowserLevelAction::kSetLaneStatus},
        // Contract v1 §4.6: "use this tab".
        {"Magican.bindTab", BrowserLevelAction::kBindTab},
        {"Magican.checkTapeBranch", BrowserLevelAction::kCheckTapeBranch},
        {"Magican.checkFirstDropNote",
         BrowserLevelAction::kCheckFirstDropNote},
        {"Magican.bindTapeBranch", BrowserLevelAction::kBindTapeBranch},
        // Contract v1 §4.8: the trace observer (P1-trace).
        {"Magican.observeLane", BrowserLevelAction::kObserveLane},
        {"Magican.peerGrantReleaseAcknowledged",
         BrowserLevelAction::kPeerGrantReleaseAcknowledged},
        {"Magican.liveRevision", BrowserLevelAction::kLiveRevision},
        {"Magican.readWheelDriver", BrowserLevelAction::kReadWheelDriver},
        {"Magican.commitPagePayment", BrowserLevelAction::kCommitPagePayment},
        {"Magican.preparePagePayment", BrowserLevelAction::kPreparePagePayment},
        {"Magican.snapshotStructure", BrowserLevelAction::kSnapshotStructure},
        {"Magican.readNative", BrowserLevelAction::kReadNative},
        {"Magican.prepareNativeScroll",
         BrowserLevelAction::kPrepareNativeScroll},
        {"Magican.scrollNative", BrowserLevelAction::kScrollNative},
        {"Magican.prepareNativeControl",
         BrowserLevelAction::kPrepareNativeControl},
        {"Magican.controlNative", BrowserLevelAction::kControlNative},
        // Contextual assist, Magician only (contract v1 §4.7, P1-menus).
        {"Magican.probeContextualAssist",
         BrowserLevelAction::kProbeContextualAssist},
        {"Magican.captureTapeFrame", BrowserLevelAction::kCaptureTapeFrame},
        {"Magican.captureContextualAssistTab",
         BrowserLevelAction::kCaptureContextualAssistTab},
        {"Magican.readOriginalLessonExecution",
         BrowserLevelAction::kReadOriginalLessonExecution},
        {"Magican.prepareAppTapePlayback",
         BrowserLevelAction::kPrepareAppTapePlayback},
        {"Magican.commitAppTapePlayback",
         BrowserLevelAction::kCommitAppTapePlayback},
        {"Magican.permitAppTapePlaybackRequest",
         BrowserLevelAction::kPermitAppTapePlaybackRequest},
        {"Magican.runOriginalLessonStep",
         BrowserLevelAction::kRunOriginalLessonStep},
        // Magician's WhatsApp ring view, Magician only (contract v1.1 §14,
        // P1-signals).
        {"Magican.setWhatsAppRing", BrowserLevelAction::kSetWhatsAppRing},
        // Profile sync's local hub endpoint and token, Magician only.
        {"Magican.setSyncEndpoint", BrowserLevelAction::kSetSyncEndpoint},
        {"Magican.listTabs", BrowserLevelAction::kListTabs},
        {"Magican.findDuplicateTabs", BrowserLevelAction::kFindDuplicateTabs},
        {"Magican.switchTab", BrowserLevelAction::kSwitchTab},
        {"Magican.closeTabs", BrowserLevelAction::kCloseTabs},
        {"Magican.groupTabs", BrowserLevelAction::kGroupTabs},
        {"Magican.ungroupTabs", BrowserLevelAction::kUngroupTabs},
        {"Magican.moveTabs", BrowserLevelAction::kMoveTabs},
        {"Magican.setTabsPinned", BrowserLevelAction::kSetTabsPinned},
        {"Magican.bookmarkTabs", BrowserLevelAction::kBookmarkTabs},
        // Contract v1.3: tab-less lanes, Magician only.
        {"Magican.promoteTarget", BrowserLevelAction::kPromoteTarget},
        {"Magican.listTablessTargets", BrowserLevelAction::kListTablessTargets},
        // T1: agent-browser branches on the product string, so the answer
        // is static (agent-browser actions.rs:8214-8221).
        {"Browser.getVersion", BrowserLevelAction::kGetVersion},
        // T2: magicutor answered these with {} (cdp_proxy.rs:1693-1698).
        {"Target.setDiscoverTargets", BrowserLevelAction::kNoop},
        {"Target.setAutoAttach", BrowserLevelAction::kNoop},
        {"Target.setRemoteLocations", BrowserLevelAction::kNoop},
        {"Target.activateTarget", BrowserLevelAction::kActivateTarget},
        {"Target.getTargets", BrowserLevelAction::kGetTargets},
        {"Target.createTarget", BrowserLevelAction::kCreateTarget},
        {"Target.attachToTarget", BrowserLevelAction::kAttachToTarget},
        {"Target.detachFromTarget", BrowserLevelAction::kDetachFromTarget},
        {"Target.closeTarget", BrowserLevelAction::kCloseTarget},
    });

// DM4, DM5: refused on any session, on top of what content refuses for an
// untrusted client.
constexpr auto kDeniedOnSessions = base::MakeFixedFlatSet<std::string_view>({
    // Sets navigator.webdriver; Google sign-in rejects automated browsers.
    "Emulation.setAutomationOverride",
    // Ends in a fatal NOTREACHED in the renderer's IO session: a scoped
    // client could crash any tab it owns, a bound owner tab included
    // (blink devtools_session.cc:135-145).
    "Page.crash",
    // Makes the tab ignore every input event, the user's clicks and keys
    // included, until turned off: a lane could lock the owner out of a tab
    // it holds (C1, 1 Dec 19:55).
    "Input.setIgnoreInputEvents",
    // The same lockout by another route: in searchForNode mode the inspect
    // tool swallows every mouse-down, tap and pointer-down from the user,
    // and stays on (inspect_tools.cc:273-302). No client uses the Overlay
    // domain.
    "Overlay.setInspectMode",
    // Runs a nested loop that ignores input and pauses every page of the
    // renderer process, the user's own tabs included, until
    // Runtime.runIfWaitingForDebugger; detaching does not release it
    // (web_dev_tools_agent_impl.cc:197-208, :251-276,
    // scoped_page_pauser.cc:62-71). No client uses it.
    "Page.waitForDebugger",
    // No upper bound, and it throttles the whole renderer process: at a high
    // rate the tab, and the user's tabs sharing its process, freeze until
    // the lane detaches (inspector_emulation_agent.cc:595-602,
    // thread_cpu_throttler.cc:91-146). No client uses it.
    "Emulation.setCPUThrottlingRate",
    // While on, the user's drag-and-drop in the tab goes to the client
    // instead of the page. No client uses it.
    "Input.setInterceptDrags",
    // Cookie scope B2: wipe every cookie the user has, on any session
    // (network_handler.cc, storage_handler.cc:491-505).
    "Network.clearBrowserCookies",
    "Storage.clearCookies",
    // Same kind of profile-wide wipe, of every site's HTTP cache
    // (network_handler.cc:2325-2338).
    "Network.clearBrowserCache",
    "Page.setDownloadBehavior",
    "Target.attachToBrowserTarget",
    "Target.closeTarget",
    "Target.createBrowserContext",
    "Target.createTarget",
    "Target.disposeBrowserContext",
    "Target.exposeDevToolsProtocol",
});

// T2: client auto-attach on a page session must not reach content, or child
// targets would wait for a resume the parity path never sends.
constexpr auto kNoopOnSessions = base::MakeFixedFlatSet<std::string_view>({
    "Target.setAutoAttach",
    "Target.setDiscoverTargets",
});

// G3 read-only allowlist.
constexpr auto kAllowedUnderUserControl =
    base::MakeFixedFlatSet<std::string_view>({
        "DOM.describeNode",
        "DOM.enable",
        "DOM.getBoxModel",
        "DOM.getDocument",
        "DOM.querySelector",
        "DOM.querySelectorAll",
        "DOMSnapshot.captureSnapshot",
        "Network.enable",
        "Page.captureScreenshot",
        "Page.enable",
        "Page.getFrameTree",
        "Page.getLayoutMetrics",
        "Runtime.enable",
        "Target.detachFromTarget",
    });

constexpr auto kFloodProneEvents = base::MakeFixedFlatSet<std::string_view>({
    "Animation.animationCreated",
    "Animation.animationStarted",
    "Animation.animationUpdated",
    "CSS.fontsUpdated",
    "CSS.mediaQueryResultChanged",
    "CSS.styleSheetChanged",
    "DOM.attributeModified",
    "DOM.attributeRemoved",
    "DOM.characterDataModified",
    "DOM.childNodeCountUpdated",
    "DOM.childNodeInserted",
    "DOM.childNodeRemoved",
    "DOM.distributedNodesUpdated",
    "DOM.inlineStyleInvalidated",
    "DOM.pseudoElementAdded",
    "DOM.pseudoElementRemoved",
    "DOM.scrollableFlagUpdated",
    "DOM.setChildNodes",
});

}  // namespace

BrowserLevelAction ClassifyBrowserLevel(std::string_view method) {
  auto it = kBrowserLevel.find(method);
  return it == kBrowserLevel.end() ? BrowserLevelAction::kDenied : it->second;
}

SessionAction ClassifySessionMethod(std::string_view method) {
  if (method == "Target.detachFromTarget") {
    return SessionAction::kDetachFromTarget;
  }
  if (kNoopOnSessions.contains(method)) {
    return SessionAction::kNoop;
  }
  // Browser.* and Magican.* never reach a tab: the tab is not the browser.
  if (kDeniedOnSessions.contains(method) ||
      base::StartsWith(method, "Browser.") ||
      base::StartsWith(method, "Magican.")) {
    return SessionAction::kDenied;
  }
  return SessionAction::kForward;
}

bool IsAllowedUnderUserControl(std::string_view method) {
  return kAllowedUnderUserControl.contains(method) ||
         base::StartsWith(method, "Accessibility.get");
}

bool IsFloodProneEvent(std::string_view method) {
  return kFloodProneEvents.contains(method);
}

}  // namespace magican::automation
