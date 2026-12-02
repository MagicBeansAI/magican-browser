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
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/automation/client_identity.h"
#include "chrome/browser/magican/automation/cookie_scope.h"
#include "chrome/browser/magican/automation/lane_registry.h"
#include "chrome/browser/magican/automation/surface_title.h"
#include "chrome/browser/magican/automation/world_guard.h"

namespace magican::automation {

class AutomationSession;

// One restricted DevTools client on one tab. Destroying it detaches.
class TabChannel {
 public:
  virtual ~TabChannel() = default;
  // Sends one CDP message (JSON) to the tab's agent host.
  virtual void Send(std::string message) = 0;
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
  virtual ~AutomationHost() = default;

  virtual LaneRegistry& registry() = 0;
  // nullopt refuses a scoped mutation; zero preserves the legacy path when
  // Wheel is disabled. A changed revision invalidates a reservation.
  virtual std::optional<uint64_t> WheelMutationRevision(TabKey tab) const;
  // Closing a run hands tabs actually taken by the user back to them.
  virtual bool KeepWheelHeldTab(TabKey tab) const;
  // "<product>/<version>" for the hello reply.
  virtual std::string BrowserProduct() = 0;
  // Every tab the restricted client may attach to (url_policy applied).
  virtual std::vector<TabTarget> ListTabs() = 0;
  // An attachable tab by DevTools targetId.
  virtual std::optional<TabTarget> FindTarget(std::string_view target_id) = 0;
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
  using NativeControl =
      base::OnceCallback<void(std::string, base::TimeTicks, NativeInputReply)>;
  using PrepareNativeControlReply =
      base::OnceCallback<void(base::expected<NativeControl, NativeInputError>)>;
  virtual bool HasNativeControls() const;
  virtual void PrepareNativeControl(const std::string& lane,
                                    TabKey tab,
                                    const std::string& selector,
                                    NativeControlAction action,
                                    PrepareNativeControlReply reply);

  // Contextual assist on Magician's control connection (contract v1
  // addition, out/contract-browser-sock-v1-draft-P1menus.md): the result
  // object, or the message of a JSON-RPC error. The defaults offer none, so
  // the methods are refused with -32601.
  using ControlReply = base::OnceCallback<void(
      base::expected<base::DictValue, std::string>)>;
  virtual bool ContextualAssistAvailable();
  virtual void ProbeContextualAssist(ControlReply reply);
  virtual void CaptureContextualAssistTab(std::optional<int> tab_id,
                                          ControlReply reply);

  // Magican.setWhatsAppRing on Magician's control connection (contract
  // v1.1 §14, P1-signals): Magician's WhatsApp ring view changed to `phase`,
  // for the browser's call `call_id`, with a refusal's `reason` (each empty
  // when the push named none). False when the host serves no page signals;
  // the method is then refused with -32601, as the default does.
  virtual bool SetWhatsAppRing(std::string_view phase,
                               std::string_view call_id,
                               std::string_view reason);

  // A Magician control connection said hello, or is going away. Browser-to-
  // Magician events (Magican.saveSelectionToNotes) go to the open ones.
  virtual void OnControlSessionOpened(AutomationSession* session);
  virtual void OnControlSessionClosed(AutomationSession* session);
  virtual bool AcceptsLaneStatus(const LaneStatus& status) const;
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

  // The client closed its write side (EOF). Replies to messages already
  // read still go out while the connection drains, but the client is gone:
  // it is no longer a recipient of control events (contract v1 §9.3).
  void OnClientReadEnded();
  const std::optional<std::string>& lane() const { return lane_; }

  // Sends a browser-to-Magician event. Only on a Magician control
  // connection that has said hello and is not closing. True only when the
  // transport took the frame for writing; a closing connection, an
  // oversize event or a full outbound queue return false, so the caller
  // keeps what it sent or reports the action as not delivered (contract v1
  // §9.3; swap-codex-P1signals-r2 #5, swap-X3-C2-followups-r2).
  bool SendControlEvent(std::string_view method, const base::DictValue& params);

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
  // Lane authority C (contract v1 draft): Magician mints and revokes the
  // tokens clients present in hello.
  void GrantLane(int id, const base::DictValue& params);
  void RevokeLane(int id, const base::DictValue& params);
  void GrantUnscoped(int id);
  // Contract v1 §4.5.
  void SetLaneStatus(int id, const base::DictValue& params);
  // Contract v1 §4.6.
  void BindTab(int id, const base::DictValue& params);
  // Contract v1 §4.8.
  void ObserveLane(int id, const base::DictValue& params);
  void HandleNativeRead(int id, const base::DictValue& params);
  void PrepareNativeScroll(int id, const base::DictValue& params);
  void ScrollNative(int id, const base::DictValue& params);
  void OnNativeScroll(int id,
                      uint64_t generation,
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
                                 AutomationHost::NativeInputResult result);
  base::TimeTicks BeginNativeControlRequest(int id, bool dispatch);
  bool FinishNativeControlRequest(uint64_t generation);
  void SendNativeInputError(int id, AutomationHost::NativeInputError error);
  void SendNativeInputResult(int id, AutomationHost::NativeInputResult result);
  void ReadSnapshotStructure(int id, const std::string* target_id);
  void OnSnapshotTimeout(int id, uint64_t generation);
  void OnSnapshotStructure(int id,
                           TabKey tab,
                           uint64_t generation,
                           AutomationHost::SnapshotResult result);
  bool MayReadSnapshotStructure(TabKey tab) const;
  // Contextual assist (contract v1 §4.7, P1-menus): Magician only, and
  // only where the host offers it.
  void HandleProbeContextualAssist(int id);
  void HandleCaptureContextualAssistTab(int id, const base::DictValue& params);
  // Contract v1.1 §14 (P1-signals): Magician only.
  void HandleSetWhatsAppRing(int id, const base::DictValue& params);
  void ReplyControl(int id, base::expected<base::DictValue, std::string> result);
  // False once the lane's grant no longer covers this connection: the lane
  // was revoked, or granted after this connection said hello without its
  // token; or, unscoped, Magician started granting unscoped access after
  // this connection said hello without a token.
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

  Attachment* FindAttachmentByChannel(TabChannel* channel);
  // Returns the attachment a sessionId belongs to, main or child.
  Attachment* FindAttachmentBySession(const std::string& session_id);

  base::DictValue TargetInfo(const TabTarget& target, bool attached) const;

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
  base::OnceClosure close_;
  bool closing_ = false;
  // In the host's control-session list (OnControlSessionOpened): from a
  // control connection's hello until it closes, observes or goes away.
  bool control_registered_ = false;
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
  base::OneShotTimer native_control_timeout_;
  uint64_t native_control_generation_ = 0;
  bool hello_done_ = false;
  std::string client_;
  std::optional<std::string> lane_;
  // The lane token presented in hello, if any.
  std::optional<std::string> lane_token_;
  // Magician's lane-less connection: Magican.* lane management only, no
  // tabs.
  bool control_only_ = false;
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
