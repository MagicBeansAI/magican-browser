// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SESSION_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SESSION_H_

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/synchronization/atomic_flag.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/types/expected.h"
#include "base/unguessable_token.h"
#include "base/values.h"
#include "chrome/browser/magican/automation/client_identity.h"
#include "chrome/browser/magican/automation/closed_tab_log.h"
#include "chrome/browser/magican/automation/cookie_scope.h"
#include "chrome/browser/magican/automation/lane_registry.h"
#include "chrome/browser/magican/automation/method_policy.h"
#include "chrome/browser/magican/automation/surface_title.h"
#include "chrome/browser/magican/automation/world_guard.h"
#include "chrome/browser/magican/common/contextual_assist_target.h"
#include "ui/gfx/geometry/size.h"

namespace magican::automation {

class AutomationSession;
enum class BrowserLevelAction;
using TabOutputCancellation = base::RefCountedData<base::AtomicFlag>;
struct OriginalLessonExecution {
  std::string execution_id;
  std::string lane;
};
using OriginalLessonDispatch =
    base::OnceCallback<void(std::optional<OriginalLessonExecution>,
                            base::OnceCallback<void(bool)>)>;

// One restricted DevTools client on one tab. Destroying it detaches.
class TabChannel {
 public:
  virtual ~TabChannel() = default;
  // Sends one CDP message (JSON) to the tab's agent host.
  virtual void Send(std::string message) = 0;
  virtual void SendWithPointerReleaseWitness(std::string message,
                                             int wire_id,
                                             base::UnguessableToken token) {
    Send(std::move(message));
  }
};

// Receives what a TabChannel's agent host sends.
class TabChannelClient {
 public:
  virtual ~TabChannelClient() = default;
  virtual void OnTabMessage(TabChannel* channel, std::string_view message) = 0;
  // The agent host went away (tab closed or replaced). The client may
  // destroy `channel` inside this call, so the channel must call it last and
  // touch nothing of its own afterwards.
  virtual void OnTabClosed(TabChannel* channel) = 0;
};

// A tab the client may see.
struct TabTarget {
  std::string target_id;
  TabKey tab = 0;
  std::string url;
  std::string title;
};

struct TeachStagePurpose {
  std::string lesson_id;
  std::string storage_scope;
  base::UnguessableToken presentation;
  bool operator==(const TeachStagePurpose&) const = default;
};

// How Magician presents a lane (Magican.grantLane, contract v1 §4.1). A
// repeat grant replaces the fields it sets and keeps the others.
struct LanePresentation {
  LanePresentation();
  LanePresentation(const LanePresentation&);
  LanePresentation& operator=(const LanePresentation&);
  ~LanePresentation();

  // Already normalised (NormalizeLaneLabel).
  std::optional<std::string> label;
  std::optional<SurfaceKind> surface;
  std::optional<bool> focus;
  // Names the lesson of a presenter session started by the verified engine.
  // Applies to tabs created in that lane's window.
  std::optional<TeachStagePurpose> teach_stage;
};

// Why Magican.bindTab refused a tab (contract v1 §4.6).
enum class BindRefusal {
  // No such tab in the automation profile (incognito and other profiles
  // count as unknown).
  kNoSuchTab,
  // Its page is not http or https.
  kNotHttp,
  // Its page is one of Magician's own (url_policy.h IsMagicianUiUrl).
  kMagicianPage,
  // Another lane owns it.
  kOwnedByAnotherLane,
  // The lane does not own it yet and no valid bind ticket came with the
  // request: missing, wrong, used, expired, or minted for another tab or
  // profile (contract v1 §4.6, amendment 7).
  kNoTicket,
};

// Browser services the session needs. The real implementation is
// BrowserAutomationHost; tests use a fake. UI thread.
class AutomationHost {
 public:
  // A host has exactly one input owner for its entire lifetime. No wire
  // message, lane token or reconnect can switch it to another driver.
  enum class Driver { kSession, kLive };
  AutomationHost() = default;
  explicit AutomationHost(Driver driver) : driver_(driver) {}
  virtual ~AutomationHost() = default;
  bool accepts_sessions() const { return driver_ == Driver::kSession; }

  virtual LaneRegistry& registry() = 0;
  virtual base::UnguessableToken PrepareTapePointerRelease(
      const LaneCommand& command) {
    return {};
  }
  virtual base::UnguessableToken PrepareTapeInputWitness(
      const LaneCommand& command) {
    return {};
  }
  virtual void PrepareTapeDocumentWitness(const LaneCommand& command) {}
  virtual void ConfirmTapeDocumentWitness(const LaneCommand& command) {}
  virtual void NoteTapeNativeScroll(const LaneCommand& command) {}
  virtual void PrepareTapeNavigation(const LaneCommand& command,
                                     const GURL& expected_url) {}
  virtual void ConfirmTapeNavigation(
      const LaneCommand& command,
      const std::optional<base::UnguessableToken>& loader_id,
      bool require_loader_id = false) {}
  virtual void CancelTapeNavigation(const LaneCommand& command) {}
  // nullopt refuses a scoped mutation; zero preserves the legacy path when
  // Wheel is disabled. A changed revision invalidates a reservation.
  virtual std::optional<uint64_t> WheelMutationRevision(TabKey tab) const;
  // Read-only lookup. FindTarget can claim an unowned pending popup.
  virtual std::optional<TabKey> LiveTarget(std::string_view target_id) const {
    return std::nullopt;
  }
  // Ephemeral equality hint only. An empty string means AX is warming.
  // nullopt means unavailable. Neither grants authority to send input.
  virtual std::optional<std::string> LiveRevision(const std::string& lane,
                                                  TabKey tab) {
    return std::nullopt;
  }
  virtual std::string LiveDocument(TabKey tab) const { return {}; }
  // True while the tab is on screen. Content forbids freezing or unfreezing a
  // visible page, so the lane bootstrap skips Page.setWebLifecycleState then.
  virtual bool IsTabVisible(TabKey tab) const;
  // Bottom space covered by browser chrome on the focused Do pane, in DIPs.
  virtual int ComposerBottomInset(TabKey tab) const;
  // Closing a run hands tabs actually taken by the user back to them.
  virtual bool KeepWheelHeldTab(TabKey tab) const;
  virtual bool IsUserDrivingLane(const std::string& lane,
                                 std::string_view execution_id) const;
  // "<product>/<version>" for the hello reply.
  virtual std::string BrowserProduct() = 0;
  // Every tab the restricted client may attach to (url_policy applied).
  virtual std::vector<TabTarget> ListTabs() = 0;
  // Tabs `lane` owns that ListTabs hides, because MayAttachToURL rejects
  // the page. Scoped getTargets lists them with attachable false.
  virtual std::vector<TabTarget> ListUnattachableOwned(
      const std::string& lane) = 0;
  virtual ClosedTabLog& closed_tab_log() = 0;
  // An attachable tab by DevTools targetId.
  virtual std::optional<TabTarget> FindTarget(std::string_view target_id) = 0;
  // The DevTools target id currently on `tab`, or nullopt when the tab is
  // gone. The default fails closed. A viewer does not follow a contents
  // swap that keeps the handle and replaces this id.
  virtual std::optional<std::string> TargetIdFor(TabKey tab) const;
  virtual bool IsTabPrivate(TabKey tab) const;
  virtual scoped_refptr<TabOutputCancellation> GetTabOutputCancellation(
      TabKey tab);
  virtual scoped_refptr<TabOutputCancellation> GetSnapshotOutputCancellation();
  // Opens `url` in a new tab on `lane`'s task surface (contract v1 §4.1):
  // a background tab in the lane's group, made on first use. The URL has
  // already passed url_policy.
  virtual std::optional<TabTarget> CreateTab(const std::string& lane,
                                             const std::string& url,
                                             bool background) = 0;
  // Magican.grantLane's label, surface and focus for `lane`.
  virtual void SetLanePresentation(const std::string& lane,
                                   const LanePresentation& presentation) = 0;
  // The run is over (Magician's closeLane, or revokeLane): forget its
  // presentation, so a later run of the lane starts from the defaults
  // (contract v1 §4.1).
  virtual void EndLanePresentation(const std::string& lane) = 0;
  // Magican.bindTab: binds the tab whose session id (the id chrome.tabs
  // used) is `tab_id` to `lane`, and adds the sites it already committed to
  // the lane's (contract v1 §4.6).
  // `bind_ticket` is the one-time ticket the side panel minted on the
  // user's click (bind_ticket_store.h); empty when none came.
  virtual base::expected<TabTarget, BindRefusal> BindTab(
      const std::string& lane,
      int tab_id,
      std::string_view bind_ticket) = 0;
  // Magican.closeLane: the lane's `tabs` that are still open leave its task
  // group, and the lane's surface is forgotten (contract v1 §4.4).
  virtual void ReleaseLaneSurface(const std::string& lane,
                                  const std::vector<TabKey>& tabs) = 0;
  virtual bool CloseTab(TabKey tab) = 0;
  // The revoke sweep's close. True lets the caller release lane ownership:
  // Chrome accepted the close or the user chose to keep the tab.
  virtual bool CloseTabUnlessUserKeepsIt(TabKey tab);
  // Attaches a new restricted client to the tab. Null on failure.
  virtual std::unique_ptr<TabChannel> Attach(const TabTarget& target,
                                             TabChannelClient* client) = 0;

  enum class SnapshotError { kUnavailable, kDocumentChanged };
  using SnapshotResult = base::expected<base::DictValue, SnapshotError>;
  using SnapshotReply = base::OnceCallback<void(SnapshotResult)>;
  virtual void ReadSnapshotStructure(TabKey tab, SnapshotReply reply);

  enum class NativeInputError {
    kUnderUserControl,
    kWheelHeld,
    kTargetChanged,
    kUnavailable,
  };
  // A payment preparation is an untrusted page-read. A successful prepare
  // returns only bounded terms and opaque revisions; commit consumes the
  // exact prepared target once.
  using PagePaymentReply = base::OnceCallback<void(
      base::expected<base::DictValue, NativeInputError>)>;
  using PagePaymentCommitReply =
      base::OnceCallback<void(base::expected<std::string, NativeInputError>)>;
  virtual void PreparePagePayment(const std::string& lane,
                                  const std::string& execution_id,
                                  const std::string& payment_ref,
                                  const std::string& selector,
                                  PagePaymentReply reply);
  virtual void CommitPagePayment(const std::string& lane,
                                 const std::string& execution_id,
                                 const std::string& payment_ref,
                                 const std::string& document_revision,
                                 const std::string& action_revision,
                                 int64_t permit_expires_at_ms,
                                 PagePaymentCommitReply reply);
  virtual void RetirePagePayment(const std::string& payment_ref);
  virtual bool IsPagePaymentBlocked(TabKey tab) const;
  enum class NativeInputCompletion {
    kDispatched,
    kDispatchedDocumentChanged,
    kUnconfirmed,
  };
  using NativeInputResult =
      base::expected<NativeInputCompletion, NativeInputError>;
  using NativeInputReply = base::OnceCallback<void(NativeInputResult)>;

  // One-shot operations already pinned to a lane and document.
  using NativeScroll =
      base::OnceCallback<void(int delta_x, int delta_y, NativeInputReply)>;
  using PreparedNativeScroll = base::expected<NativeScroll, NativeInputError>;
  virtual bool HasNativeScroll() const;
  virtual PreparedNativeScroll PrepareNativeScroll(const std::string& lane,
                                                   TabKey tab);

  enum class NativeControlAction { kFocus, kActivate, kEdit };
  static constexpr auto kNativeControlTimeout = base::Seconds(2);
  using NativeControl = base::OnceCallback<void(std::string,
                                                base::TimeTicks,
                                                std::optional<int64_t>,
                                                NativeInputReply)>;
  using PrepareNativeControlReply =
      base::OnceCallback<void(base::expected<NativeControl, NativeInputError>)>;
  virtual bool HasNativeControls() const;
  virtual void PrepareNativeControl(const std::string& lane,
                                    TabKey tab,
                                    const std::string& selector,
                                    NativeControlAction action,
                                    PrepareNativeControlReply reply);

  // A browser-owned control method replies with an object or a fixed error.
  using ControlReply = base::OnceCallback<void(
      base::expected<base::DictValue, std::string>)>;
  virtual void HandleAppTapePlayback(AutomationSession* session,
                                     BrowserLevelAction action,
                                     const base::DictValue& params,
                                     ControlReply reply);
  virtual bool TabManagementAvailable();
  virtual bool CheckFirstDropNoteSource(const base::DictValue& params);
  virtual void HandleTabManagementRequest(AutomationSession* session,
                                          BrowserLevelAction action,
                                          const base::DictValue& params,
                                          ControlReply reply);

  // Contextual assist on Magician's control connection (contract v1
  // addition, out/contract-browser-sock-v1-draft-P1menus.md).
  virtual bool ContextualAssistAvailable();
  virtual void ProbeContextualAssist(ControlReply reply);
  virtual void CaptureTapeFrame(const std::string& lane,
                                const std::string& execution_id,
                                const std::optional<std::string>& target_id,
                                std::optional<int64_t> tape_receipt_id,
                                ControlReply reply);
  virtual void CaptureContextualAssistTab(
      std::optional<ContextualAssistCaptureTarget> target,
      ControlReply reply);

  virtual std::optional<TabTarget> BindTapeBranchSource(const std::string& lane,
                                                        int window_id,
                                                        int tab_id);
  virtual std::optional<OriginalLessonExecution> ReadOriginalLessonExecution(
      std::string_view stage_id,
      std::string_view lesson_id,
      std::string_view tab_revision,
      std::string_view scope_key);

  // Magican.setWhatsAppRing on Magician's control connection (contract
  // v1.1 §14, P1-signals): Magician's WhatsApp ring view changed to `phase`,
  // for the browser's call `call_id`, with a refusal's `reason` (each empty
  // when the push named none). False when the host serves no page signals;
  // the method is then refused with -32601, as the default does.
  virtual bool SetWhatsAppRing(std::string_view phase,
                               std::string_view call_id,
                               std::string_view reason);

  // Magican.setSyncEndpoint on Magician's signed control connection:
  // profile sync's local hub (`origin`, `token`), or none when both are
  // empty. Already validated by the session. False when the host does not
  // serve profile sync; the method is then refused with -32601.
  virtual bool SetSyncEndpoint(std::string_view origin, std::string_view token);

  // A Magician control connection said hello, or is going away. Browser-to-
  // Magician events (Magican.saveSelectionToNotes) go to the open ones.
  virtual void OnControlSessionOpened(AutomationSession* session);
  virtual void OnControlSessionClosed(AutomationSession* session);
  virtual void OnSelectionSaveReceipt(const std::string& capture_id);
  // Exact peer authority released by the verified main control stream.
  virtual bool PeerGrantReleaseAcknowledged(
      std::string_view,
      const PeerGrant&,
      std::string_view) {
    return false;
  }

  // Gap 4's late-popup boundary. A control closeLane calls this after the
  // registry classifies tabs and before any detach, session teardown or
  // CloseTab. The first call is the boundary. A
  // scoped close, a socket drop, a terminal status push and a revoke that
  // did not follow a control closeLane do not call it.
  virtual void NoteLaneEnd(const std::string& lane,
                           bool keep_tabs,
                           const std::vector<TabKey>& to_close);
  // Asks the lane's other scoped connections to close. The caller is the
  // control connection and is not among them.
  virtual void CutScopedSessions(const std::string& lane);
  // Asks the lane's fill and viewer connections to close. Other scoped
  // sessions of the lane stay. A revoke and a scoped closeLane call this.
  virtual void CutDelegatedSessions(const std::string& lane);
  // A scoped hello (a connection that named a lane). The observer never
  // does: observeLane does not set the connection's lane.
  virtual void OnScopedSessionOpened(AutomationSession* session);
  virtual void OnScopedSessionClosed(AutomationSession* session);
  virtual bool AcceptsLaneStatus(const LaneStatus& status) const;

  // Tab-less lanes (contract v1.3, P5-headless (a)). The defaults: none.
  // Whether this browser serves them at all. The session adds the verified
  // peer and Edge checks before advertising or granting.
  virtual bool TablessAvailable() const;
  enum class TablessGrant {
    kOk,
    // Every slot is held, or memory pressure refuses new lanes: -32009.
    kNoCapacity,
    kUnavailable,
  };
  // A grant of a tab-less lane: reserves its partition slot (idempotent)
  // and cancels a pending orphan reclaim. Called before the token is minted.
  virtual TablessGrant GrantTablessLane(const std::string& lane);
  // The lane's run is tab-less: its createTarget opens offscreen targets.
  virtual bool IsTablessLane(const std::string& lane) const;
  // A grant for a new run of another kind on a lane whose tab-less or
  // isolated visible run ended or was revoked: that run's targets close and
  // its slot drains now.
  virtual void EndTablessLane(const std::string& lane);
  // Isolated visible lanes (contract v1.3.1, T5 H2): a visible window of
  // the lane's own on a partition slot from the tab-less pool. Whether this
  // browser serves them: tab-less lanes are served and it has windows.
  virtual bool IsolatedVisibleAvailable() const;
  // A headless browser: no window for any lane (kNoWindowRefusal).
  virtual bool IsHeadless() const;
  // Reserves the lane's slot (idempotent) before the token is minted.
  virtual TablessGrant GrantIsolatedLane(const std::string& lane);
  // The lane's run is an isolated visible one: its createTarget opens tabs
  // in the lane's own window and partition, never in the user's jar.
  virtual bool IsIsolatedLane(const std::string& lane) const;
  enum class TablessCreateError {
    // The lane's target cap or memory pressure: -32009.
    kCapacity,
    kUnavailable,
  };
  // An offscreen target for `lane`, `url` already past url_policy, `size`
  // already clamped (tabless_policy.h ClampSize).
  virtual base::expected<TabTarget, TablessCreateError> CreateTablessTarget(
      const std::string& lane,
      const std::string& url,
      gfx::Size size);
  // Magican.promoteTarget. The error is a fixed text for -32602.
  virtual base::expected<TabTarget, std::string> PromoteTarget(
      const std::string& lane,
      std::string_view target_id,
      bool focus);
  // Magican.listTablessTargets' `lanes`.
  virtual base::ListValue ListTablessTargets();
  // The target behind `tab` lives in a lane slot's partition (a tab-less
  // target, a promoted one, or a window of theirs). The default: no.
  virtual bool InLanePartition(TabKey tab) const;

 private:
  const Driver driver_ = Driver::kSession;
};

// The protocol side of one browser.sock connection: the Magican.hello
// handshake, the emulated browser target (Browser.getVersion, Target.*), the
// method policy, and routing between the client and its tab channels.
// Spec: plans/work/out/C2-cdp-policy-spec.md; contract:
// plans/work/contract-browser-sock.md. UI thread.
class AutomationSession : public TabChannelClient, public LaneTraceSink {
 public:
  // Sends one message (JSON, no framing) to the client. False when the
  // transport did not take it (its outbound queue is over its cap).
  using SendCallback = base::RepeatingCallback<bool(std::string)>;
  using SendCancellableCallback =
      base::RepeatingCallback<bool(std::string,
                                   scoped_refptr<TabOutputCancellation>)>;
  void SetCancellableSender(SendCancellableCallback send);

  // `peer` is what the socket verified about the connected process; the
  // hello's client must match it. `close` asks the owner to close the
  // connection. It must not destroy the session synchronously.
  AutomationSession(AutomationHost* host,
                    PeerIdentity peer,
                    SendCallback send,
                    base::OnceClosure close);
  AutomationSession(const AutomationSession&) = delete;
  AutomationSession& operator=(const AutomationSession&) = delete;
  ~AutomationSession() override;

  // One message from the client, already split on NUL.
  void OnClientMessage(std::string_view message);

  bool hello_done() const { return hello_done_; }
  bool has_verified_peer() const { return peer_.verified; }

  // The client closed its write side (EOF). Replies to messages already
  // read still go out while the connection drains, but the client is gone:
  // it is no longer a recipient of control events (contract v1 §9.3).
  void OnClientReadEnded();
  // The connection is going away while the browser runs (read error, write
  // failure, or the end of the drain after EOF); not called at server
  // shutdown. The Edge worker's private control connection then ends every
  // Edge lane it still holds, as an orderly teardown would (Gap 5, X3 r1 I5).
  void OnConnectionLost();
  const std::optional<std::string>& lane() const { return lane_; }
  // A fill or a viewer. A revoke or a scoped closeLane ends it for good.
  bool delegated() const { return fill_ || viewer_root_.has_value(); }
  // A control closeLane ended this connection's lane. The close callback
  // must not destroy the session synchronously.
  void CloseFromLaneEnd();

  // Sends a browser-to-Magician event. Only on a Magician control
  // connection that has said hello and is not closing. True only when the
  // transport took the frame for writing; a closing connection, an
  // oversize event or a full outbound queue return false, so the caller
  // keeps what it sent or reports the action as not delivered (contract v1
  // §9.3; swap-codex-P1signals-r2 #5, swap-X3-C2-followups-r2).
  bool SendControlEvent(
      std::string_view method,
      const base::DictValue& params,
      scoped_refptr<TabOutputCancellation> cancellation = nullptr);

  // The grant belongs to this exact verified control connection. The
  // native producer owns the live document and final admission check.
  bool CanContinueTapeBranch() const;
  std::string MintTapeBranchGrant(
      base::DictValue source,
      base::RepeatingCallback<bool()> still_current);
  bool CanRunOriginalLessonStep() const;
  bool RequestAppTapePermit(base::DictValue params);
  std::string MintOriginalLessonGrant(base::DictValue expected,
                                      OriginalLessonDispatch dispatch);

  // Contract v1.3: a tab-less target became a tab. The same WebContents
  // and DevTools target, so attachments stay; only the browser-side key
  // changes. Prepared native actions on the old key are dropped.
  void OnTabRekeyed(TabKey from, TabKey to);
  void OnTabPrivacyEnabled(TabKey tab,
                           const std::string& target_id,
                           bool lane_owned_tab);

  // TabChannelClient:
  void OnTabMessage(TabChannel* channel, std::string_view message) override;
  void OnTabClosed(TabChannel* channel) override;

  // LaneTraceSink (contract v1 §4.8, §5.3), once Magican.observeLane made
  // this connection the lane's observer:
  void SendTraceFrame(std::string_view method, base::DictValue params) override;
  void EndTrace(const std::string& lane, bool end_marker) override;

 private:
  // One attached tab: the channel plus its sessions.
  struct Attachment {
    Attachment();
    ~Attachment();

    std::unique_ptr<TabChannel> channel;
    TabTarget target;
    std::string main_session_id;
    // Chrome-issued child (OOPIF) session ids on this channel (F4).
    std::set<std::string> child_session_ids;
    std::deque<std::pair<std::string, base::DictValue>> deferred_bootstrap;
    // (sessionId, id) of Runtime.evaluate calls awaiting a reply (DM8).
    std::set<std::pair<std::string, int>> pending_evaluates;
    // Client commands sent to content under an internal id because their
    // replies need work before the client sees them, keyed by that id. The
    // client's own id is never sent, so a repeated or colliding client id
    // cannot make one reply pass for another.
    enum class ReplyWork {
      // A whole-partition cookie read: filter to the lane's sites (B2).
      kFilterCookies,
      // Page.createIsolatedWorld: the new world may be named (WorldGuard).
      kAllowIsolatedWorld,
      // A batch cookie write that dropped other sites' cookies: the reply
      // lists them (contract v1 §7.1).
      kListDroppedSites,
    };
    struct PendingReply {
      int client_id = 0;
      std::string session_id;
      ReplyWork work = ReplyWork::kFilterCookies;
    };
    std::map<int, PendingReply> pending_replies;
    // kListDroppedSites: the dropped sites, by the internal id.
    std::map<int, std::vector<std::string>> dropped_sites;
    // URLs of requests Fetch paused on this tab, by requestId, so a response
    // override can be checked against the lane's sites (cookie scope B2).
    // Bounded: past the cap the lowest key goes, which fails closed (an
    // unknown request counts as outside the lane).
    std::map<std::string, std::string> paused_request_urls;
    // Fetch.authRequired challenges on this tab, by requestId, until
    // answered. Bounded like paused_request_urls.
    std::map<std::string, AuthChallenge> auth_challenges;
    // Execution contexts scoped clients may name on this tab; extension
    // content-script worlds are never among them.
    WorldGuard world_guard;
    // Contract v1 §9.2: this attachment's generation, and the commands
    // reported to LaneCommandObservers awaiting their reply, keyed by
    // (sessionId, the id the command went out under). Bounded: past the cap
    // the lowest key goes and that command gets no completion call.
    int generation = 0;
    std::map<std::pair<std::string, int>, LaneCommand> observed_commands;
    // Request ids are scoped to a DevTools session and attachment generation.
    // The bool marks an XHR/Fetch response whose MIME type is textual.
    struct TraceRequest {
      uint64_t trace_epoch = 0;
      bool body_eligible = false;
      bool text_response = false;
    };
    std::map<std::pair<std::string, std::string>, TraceRequest> trace_requests;
    struct PendingTraceBody {
      uint64_t trace_epoch = 0;
      std::string method;
      base::DictValue params;
      int generation = 0;
      std::string target_id;
      TabKey tab = 0;
      std::optional<std::string> child_session;
    };
    std::map<std::pair<std::string, int>, PendingTraceBody> trace_bodies;
  };

  void HandleHello(int id, const base::DictValue& params);
  void CheckOrBindTapeBranch(int id, const base::DictValue& params, bool bind);
  void ReadOriginalLessonExecution(int id, const base::DictValue& params);
  void RunOriginalLessonStep(int id, const base::DictValue& params);
  // Gap 5: on a control connection, whether `action` with `params` may run.
  // Magician's control connection never manages an Edge lane; the Edge
  // worker's private control connection manages only the Edge lanes it
  // granted, and has no other control method.
  bool ControlMayAct(BrowserLevelAction action,
                     const base::DictValue& params) const;
  // For the Edge control connection whose client is gone: a control
  // closeLane (keepTabs false: close what the lane opened, end the run, and
  // with Gap 2 cut its scoped sessions), then revokeLane, for each lane it
  // still holds. Replies go nowhere.
  void EndEdgeLanes();
  void HandleBrowserLevel(int id,
                          const std::string& method,
                          const base::DictValue& params);
  void HandleSessionMessage(int id,
                            const std::string& session_id,
                            const std::string& method,
                            base::DictValue params);

  void GetTargets(int id);
  void CreateTarget(int id, const base::DictValue& params);
  void AttachToTarget(int id, const base::DictValue& params);
  void DetachFromTarget(int id,
                        const base::DictValue& params,
                        const std::string* message_session_id);
  void CloseTarget(int id, const base::DictValue& params);
  void CloseLane(int id, const base::DictValue& params);
  void ClosedTabs(int id, const base::DictValue& params);
  void PinClosedTab(int id, const base::DictValue& params);
  void UnpinClosedTab(int id, const base::DictValue& params);
  // Control may name any lane. A scoped connection may name only its own.
  // `refused` is a fixed sentence, with no param in it.
  bool ClosedTabLaneAllowed(int id,
                            const std::string& lane,
                            std::string_view refused);
  ClosedTabLog::Clock ClosedTabClock(const std::string& lane) const;
  // Tabs CloseLane released while the handle still lives. Not a close.
  void NoteTabsLeftOpen(const LaneRegistry::CloseResult& closed);
  // Lane authority C (contract v1 draft): Magician mints and revokes the
  // tokens clients present in hello.
  void GrantLane(int id, const base::DictValue& params);
  void RevokeLane(int id, const base::DictValue& params);
  // Closes or ungroups tabs an ended run still owns. No second EndRun,
  // status clear, traceEnd or late-popup boundary.
  void SweepEndedRun(const std::string& lane, bool keep_tabs);
  void GrantFill(int id, const base::DictValue& params);
  // Contract v1 §4.5.
  void SetLaneStatus(int id, const base::DictValue& params);
  bool PeerGrantReleaseAcknowledged(const base::DictValue& params);
  void ReadLiveRevision(int id, const base::DictValue& params);
  void ReadWheelDriver(int id, const base::DictValue& params);
  // Contract v1 §4.6.
  void BindTab(int id, const base::DictValue& params);
  // Contract v1 §4.8.
  void ObserveLane(int id, const base::DictValue& params);
  // Contract v1.3, control only.
  void PromoteTarget(int id, const base::DictValue& params);
  void ListTablessTargets(int id);
  void HandleNativeRead(int id, const base::DictValue& params);
  void PrepareNativeScroll(int id, const base::DictValue& params);
  void ScrollNative(int id, const base::DictValue& params);
  void OnNativeScroll(int id,
                      uint64_t generation,
                      std::optional<LaneCommand> tape_action,
                      AutomationHost::NativeInputResult result);
  void OnNativeScrollTimeout(int id, uint64_t generation);
  void PrepareNativeControl(int id, const base::DictValue& params);
  void ControlNative(int id, const base::DictValue& params);
  void OnNativeControlPrepared(
      int id,
      uint64_t generation,
      TabKey tab,
      AutomationHost::NativeControlAction action,
      base::expected<AutomationHost::NativeControl,
                     AutomationHost::NativeInputError> result);
  void OnNativeControlDispatched(int id,
                                 uint64_t generation,
                                 std::optional<LaneCommand> tape_action,
                                 AutomationHost::NativeInputResult result);
  std::optional<LaneCommand> BeginNativeTapeAction(TabKey tab,
                                                  std::string_view action);
  void CompleteNativeTapeAction(
      const std::optional<LaneCommand>& command,
      const AutomationHost::NativeInputResult& result);
  base::TimeTicks BeginNativeControlRequest(int id, bool dispatch);
  bool FinishNativeControlRequest(uint64_t generation);
  void SendNativeInputError(int id, AutomationHost::NativeInputError error);
  void SendNativeInputResult(int id, AutomationHost::NativeInputResult result);
  void ReadSnapshotStructure(int id, const std::string* target_id);
  void PreparePagePayment(int id, const base::DictValue& params);
  void CommitPagePayment(int id, const base::DictValue& params);
  void OnSnapshotTimeout(int id, uint64_t generation);
  void OnSnapshotStructure(int id,
                           TabKey tab,
                           uint64_t generation,
                           AutomationHost::SnapshotResult result);
  bool MayReadSnapshotStructure(TabKey tab) const;
  // Contextual assist (contract v1 §4.7, P1-menus): Magician only, and
  // only where the host offers it.
  void HandleProbeContextualAssist(int id);
  void HandleCaptureTapeFrame(int id, const base::DictValue& params);
  void HandleCaptureContextualAssistTab(int id, const base::DictValue& params);
  // Contract v1.1 §14 (P1-signals): Magician only.
  void HandleSetWhatsAppRing(int id, const base::DictValue& params);
  void HandleSetSyncEndpoint(int id, const base::DictValue& params);
  void ReplyPrivacySensitiveControl(
      int id,
      scoped_refptr<TabOutputCancellation> cancellation,
      base::expected<base::DictValue, std::string> result);
  void ReplyControl(int id, base::expected<base::DictValue, std::string> result);
  // False once the lane's grant no longer covers this connection: the lane
  // was revoked, or granted after this connection said hello without its
  // token.
  bool LaneAuthorityHolds() const;

  void SendBootstrap(const std::string& main_session_id);
  void ReplayDeferredBootstrap(const std::string& main_session_id,
                               int generation,
                               uint64_t revision);
  // Sends one of the session's own commands on `attachment`'s channel.
  // `child_session_id` addresses one of the attachment's OOPIF children.
  void SendInternal(Attachment& attachment,
                    std::string_view method,
                    base::DictValue params,
                    const std::string* child_session_id = nullptr);
  // Posted: Runtime.enable on a new OOPIF child, so its contexts are
  // reported and WorldGuard can allow them.
  void EnableRuntimeOnChild(const std::string& main_session_id,
                            const std::string& child_session_id);
  void DetachMainSession(const std::string& main_session_id);
  // Detaches and tells the client, as real Chrome does when a target goes.
  // Takes the id by value: callers pass the attachment's own copy, which the
  // detach destroys.
  void DetachAndNotify(std::string main_session_id);
  // Contract v1 §9.2: reports an accepted command to the LaneCommand-
  // Observers and remembers it until its reply, which goes out as `wire_id`.
  void ReportCommand(Attachment& attachment,
                     const std::string& session_id,
                     int wire_id,
                     const std::string& method,
                     const base::DictValue& params);
  // Reports the reply to a command ReportCommand remembered, if it is one.
  void ReportCompletion(Attachment& attachment,
                        const std::string& session_id,
                        int wire_id,
                        const base::DictValue& reply);
  void EmitTraceEvent(const Attachment& attachment,
                      const std::string& session_id,
                      std::string_view method,
                      const base::DictValue& params);
  void EmitTraceGap(size_t dropped);
  void RequestTraceBody(Attachment& attachment,
                        const std::string& session_id,
                        const std::string& request_id,
                        std::string_view method,
                        const base::DictValue& params);
  void FinishTraceBody(const std::string& session_id,
                       int internal_id,
                       const base::DictValue* reply);
  void ClearTraceState(const std::string& lane);
  // A scoped lane drives only tabs it still owns: a tab handed to the user
  // by Magican.closeLane or dropped from the lane is detached (spec O5, O10).
  bool LaneStillOwns(const Attachment& attachment) const;
  bool LiveGuardAllows(TabKey tab, bool start);
  // A viewer sees its target and popups opened from it while it is up,
  // while each opener still has the DevTools id from that opening. A
  // contents replacement drops the edges under that opener. A navigation
  // that keeps the contents keeps the id and those popups. Every other
  // connection may see any tab the later checks allow.
  bool MaySeeTab(TabKey tab) const;

  Attachment* FindAttachmentByChannel(TabChannel* channel);
  // Returns the attachment a sessionId belongs to, main or child.
  Attachment* FindAttachmentBySession(const std::string& session_id);

  // `opener_id` is set on a viewer's admitted popup. Other rows omit it.
  base::DictValue TargetInfo(const TabTarget& target,
                             bool attached,
                             bool attachable = true,
                             const std::string* opener_id = nullptr) const;

  bool IsVerifiedMainControl() const;
  void SendResult(int id,
                  base::DictValue result,
                  const std::string* session_id = nullptr);
  void SendError(int id,
                 int code,
                 std::string_view message,
                 const std::string* session_id = nullptr);
  // Both return whether the transport took the message.
  bool SendEvent(std::string_view method,
                 base::DictValue params,
                 const std::string* session_id = nullptr);
  bool SendToClient(base::DictValue message);
  void RequestClose();
  // Leaves the host's control-session list, once.
  void LeaveControlSessions();

  const raw_ptr<AutomationHost> host_;
  const PeerIdentity peer_;
  SendCallback send_;
  SendCancellableCallback send_cancellable_;
  scoped_refptr<TabOutputCancellation> output_cancellation_;
  base::OnceClosure close_;
  bool closing_ = false;
  // In the host's control-session list (OnControlSessionOpened): from a
  // control connection's hello until it closes, observes or goes away.
  bool control_registered_ = false;
  // A lane-less `magician` hello on the public socket while the control
  // role is the supervisor's channel (LaneRegistry::
  // ControlOnlyOverSupervisorChannel): not a control connection, and its
  // only allowed method is Magican.observeLane, which needs the lane's
  // token (P5-headless; the observer stays on browser.sock).
  bool observe_only_ = false;
  // Set by OnClientReadEnded.
  bool client_gone_ = false;
  // The transport refused a frame, so the connection is closing (outbound
  // queue over its cap). No longer a control recipient.
  bool transport_refused_ = false;
  // Contextual-assist requests whose reply has not come back, by id. Settled
  // with an error before this connection becomes an observer.
  // A multiset: a client that reuses an id while a request is pending gets
  // both replies.
  std::multiset<int> pending_control_replies_;
  // Set while the destructor releases channels: content calls back into the
  // client during DetachClient (child Target.detachedFromTarget events).
  bool destroying_ = false;

  base::OneShotTimer snapshot_timeout_;
  bool snapshot_pending_ = false;
  uint64_t snapshot_generation_ = 0;
  struct PreparedScroll {
    std::string ref;
    TabKey tab;
    base::TimeTicks expiry;
    AutomationHost::NativeScroll run;
  };
  std::optional<PreparedScroll> prepared_scroll_;
  base::OneShotTimer native_scroll_timeout_;
  uint64_t native_scroll_generation_ = 0;
  struct PreparedControl {
    std::string ref;
    TabKey tab;
    AutomationHost::NativeControlAction action;
    base::TimeTicks expiry;
    AutomationHost::NativeControl run;
  };
  std::optional<PreparedControl> prepared_control_;
  struct PreparedPagePayment {
    std::string lane;
    std::string execution_id;
    std::string ref;
    std::string document_revision;
    std::string action_revision;
    base::TimeTicks expiry;
  };
  std::optional<PreparedPagePayment> prepared_page_payment_;
  base::OneShotTimer native_control_timeout_;
  uint64_t native_control_generation_ = 0;
  bool hello_done_ = false;
  std::string client_;
  std::optional<std::string> lane_;
  // The lane token presented in hello, if any.
  std::optional<std::string> lane_token_;
  // Magician's lane-less connection: Magican.* lane management only, no
  // tabs. Also set on an observe-only connection (observe_only_), which the
  // dispatch gate limits to Magican.observeLane before any handler runs.
  bool control_only_ = false;
  struct OriginalLessonGrant {
    base::DictValue expected;
    base::TimeTicks expires;
    OriginalLessonDispatch dispatch;
  };
  std::optional<OriginalLessonGrant> original_lesson_grant_;
  struct TapeBranchGrant {
    base::DictValue source;
    base::TimeTicks expires;
    base::RepeatingCallback<bool()> still_current;
  };
  std::vector<TapeBranchGrant> tape_branch_grants_;
  // Capture IDs actually sent with receipt opt-in on this connection.
  std::deque<std::string> pending_selection_save_receipts_;
  // MagicVault presented a grantFill token with no target (contract v1
  // §4.3b). Scoped to the lane, and it cannot closeLane.
  bool fill_ = false;
  // Magician presented a grantFill token that named a target. It sees
  // that tab and a popup claimed after hello, and nothing else of the lane.
  std::optional<TabKey> viewer_root_;
  uint64_t viewer_after_ = 0;
  // The DevTools target id grantFill named. A contents swap that keeps the
  // tab handle and changes this id is no longer this viewer's tab.
  std::string viewer_target_id_;
  // The lane's grant generation at hello. Revoke moves it, so a later grant
  // does not revive this connection.
  uint64_t delegated_generation_ = 0;
  // Gap 5: the Edge worker's private control connection (a control_only_
  // connection with InternalRole::kEdgeControl), and the Edge lanes it
  // granted and has not revoked. They are revoked when it goes away.
  bool edge_control_ = false;
  std::set<std::string> edge_lanes_;
  // Set once Magican.observeLane made this connection the lane's observer:
  // it then only receives trace frames (contract v1 §4.8).
  std::optional<std::string> observed_lane_;
  base::CallbackListSubscription trace_stopped_subscription_;

  // Keyed by main session id.
  std::map<std::string, std::unique_ptr<Attachment>> attachments_;
  // Child session id -> main session id.
  std::map<std::string, std::string> child_to_main_;

  // Main sessions with a detach already posted.
  std::set<std::string> pending_detaches_;

  // Ids for the session's own bootstrap commands. Negative and far from the
  // ids clients use, so their replies can be told apart and dropped.
  int next_internal_id_;

  base::WeakPtrFactory<AutomationSession> weak_factory_{this};
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SESSION_H_
