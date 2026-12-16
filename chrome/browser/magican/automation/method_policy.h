// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_METHOD_POLICY_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_METHOD_POLICY_H_

#include <string_view>

// Method classification for the restricted automation client. Rule ids refer
// to plans/work/out/C2-cdp-policy-spec.md.
namespace magican::automation {

// JSON-RPC error codes on browser.sock (contract-browser-sock.md, spec §2.6).
inline constexpr int kErrorGeneric = -32000;          // CDP's own server error.
inline constexpr int kErrorHelloRequired = -32001;    // Contract §Handshake.
inline constexpr int kErrorUnderUserControl = -32002;  // Spec G4.
inline constexpr int kErrorResponseTooLarge = -32003;  // Spec §4.4.
// Cookie scope B2: a cookie or storage method aimed outside the lane's
// sites (contract v1 draft).
inline constexpr int kErrorOutsideLaneSites = -32004;
inline constexpr int kErrorNativeReadBusy = -32005;
// -32006 is reserved for Wheel refusal.
inline constexpr int kErrorNativeDocumentChanged = -32007;
inline constexpr int kErrorNativeControlUnavailable = -32008;
// Contract v1.3 (P5-headless (a)): no tab-less slot or target is left, or
// memory pressure refuses new tab-less work.
inline constexpr int kErrorTablessCapacity = -32009;
inline constexpr int kErrorMethodNotAllowed = -32601;  // Contract §Scope.

// The Wheel refusal uses its own v1.2 code.
inline constexpr int kErrorWheelHeld = -32006;

inline constexpr char kHelloMethod[] = "Magican.hello";

// What the browser-level endpoint does with a message that carries no
// sessionId (spec §2.4, §2.5).
enum class BrowserLevelAction {
  kHello,                         // Magican.hello.
  kCloseLane,                     // Magican.closeLane (spec §4.2).
  kClosedTabs,                    // Magican.closedTabs (cutover gap 1).
  kPinClosedTab,                  // Magican.pinClosedTab.
  kUnpinClosedTab,                // Magican.unpinClosedTab.
  kGrantLane,                     // Magican.grantLane (contract v1 draft).
  kRevokeLane,                    // Magican.revokeLane (contract v1 draft).
  kGrantFill,                     // Magican.grantFill (contract v1 §4.3b).
  kSetLaneStatus,                 // Magican.setLaneStatus (contract v1 §4.5).
  kPeerGrantReleaseAcknowledged,  // Exact peer-authority release result.
  kLiveRevision,
  kReadWheelDriver,  // Magican.readWheelDriver (read-only, Magician only).
  kCheckTapeBranch,
  kCheckFirstDropNote,
  kBindTapeBranch,
  kBindTab,            // Magican.bindTab (contract v1 §4.6).
  kObserveLane,        // Magican.observeLane (contract v1 §4.8).
  kSnapshotStructure,  // Magican.snapshotStructure, native assistant.
  kPreparePagePayment,
  kCommitPagePayment,
  kReadNative,         // Magican.readNative, registered isolated reads.
  kPrepareNativeScroll,
  kScrollNative,
  kPrepareNativeControl,
  kControlNative,
  // Contract v1 §4.7 (P1-menus): Magician only.
  kProbeContextualAssist,        // Magican.probeContextualAssist.
  kCaptureTapeFrame,             // Magican.captureTapeFrame.
  kCaptureContextualAssistTab,   // Magican.captureContextualAssistTab.
  kReadOriginalLessonExecution,  // Read-only original document proof.
  kRunOriginalLessonStep,  // Magican.runOriginalLessonStep.
  kPrepareAppTapePlayback,
  kCommitAppTapePlayback,
  kPermitAppTapePlaybackRequest,
  // Contract v1.1 §14 (P1-signals): Magician only.
  kSetWhatsAppRing,  // Magican.setWhatsAppRing.
  // Profile sync's local hub endpoint: signed Magician control connection
  // only.
  kSetSyncEndpoint,  // Magican.setSyncEndpoint.
  // Phase 3 tab management: signed Magician control connection only.
  kListTabs,
  kFindDuplicateTabs,
  kSwitchTab,
  kCloseTabs,
  kGroupTabs,
  kUngroupTabs,
  kMoveTabs,
  kSetTabsPinned,
  kBookmarkTabs,
  // Contract v1.3 (P5-headless (a)): signed Magician control connection only.
  kPromoteTarget,       // Magican.promoteTarget.
  kListTablessTargets,  // Magican.listTablessTargets.
  kGetVersion,          // T1: static answer.
  kNoop,                // T2: answered with {}.
  kGetTargets,          // T3.
  kCreateTarget,        // T4.
  kAttachToTarget,      // T5.
  kDetachFromTarget,    // T6.
  kCloseTarget,         // T7.
  kActivateTarget,      // T2 / SD3.
  kDenied,              // DM1, DM2, T9, T11: -32601.
};

BrowserLevelAction ClassifyBrowserLevel(std::string_view method);

// What happens to a message sent on a tab or child session.
enum class SessionAction {
  kForward,           // Sent to the tab's DevTools agent host.
  kNoop,              // T2: page-session Target.setAutoAttach and friends.
  kDetachFromTarget,  // T6 may also arrive on a session.
  kDenied,            // DM4, DM5: -32601.
};

SessionAction ClassifySessionMethod(std::string_view method);

// G3: methods still allowed while the user holds the tab. Everything else is
// refused with kErrorUnderUserControl, because a read cannot be told from a
// write for Runtime.evaluate and friends.
bool IsAllowedUnderUserControl(std::string_view method);

// F6: high-frequency events dropped before forwarding
// (magicutor/extension/debugger.js:15-34).
bool IsFloodProneEvent(std::string_view method);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_METHOD_POLICY_H_
