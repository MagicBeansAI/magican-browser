// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_LANE_OBSERVERS_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_LANE_OBSERVERS_H_

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/observer_list.h"
#include "base/observer_list_types.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect_f.h"
#include "chrome/browser/magican/automation/tab_key.h"

// In-process seams other Phase 1 features consume without editing the
// automation session: the overlay (X2), trace capture (X1) and the task
// surface. Contract v1 §9 (plans/work/out/contract-browser-sock-v1.md).
// Everything here is UI thread only.

namespace magican::automation {

// A native run's state as Magician pushes it (Magican.setLaneStatus,
// contract v1 §4.5). The sets are the extension's normalised ones
// (magicutor/extension/execution_status.js:8-36).
enum class LaneRunStatus {
  kRunning,
  kWaitingUser,
  kPaused,
  kWaitingChildren,
  kSucceeded,
  kFailed,
};

// What the user asked of the run from the overlay (contract v1 §5.2).
enum class ExecutionControlAction {
  kStop,
  kCancel,
  kResume,
  kDone,
  kKeepTrying,
  kPause,
};

// The wire name: stop, cancel, resume, done, keep_trying or pause.
std::string_view ExecutionControlActionName(ExecutionControlAction action);
// The action for a wire name; nullopt for anything else.
std::optional<ExecutionControlAction> ParseExecutionControlAction(
    std::string_view name);

// Magican.executionControlRequested's params (contract v1 §5.2).
base::DictValue ExecutionControlParams(std::string_view request_id,
                                       std::string_view lane,
                                       std::string_view execution_id,
                                       ExecutionControlAction action,
                                       bool from_wheel = false);

// Magican.setLaneStatus's `status` (contract v1 §4.5); nullopt for anything
// else.
std::optional<LaneRunStatus> ParseLaneRunStatus(std::string_view status);

// Exact remote authority projected by Magician for a peer-driven run. The
// generation is the peer-admission UUID, independent of the local lane grant.
struct PeerGrant {
  std::string workspace_id;
  std::string tab_id;
  std::string lane;
  std::string execution_id;
  std::string generation;

  bool operator==(const PeerGrant&) const = default;
};

struct LaneStatus {
  LaneStatus();
  LaneStatus(const LaneStatus&);
  LaneStatus& operator=(const LaneStatus&);
  LaneStatus(LaneStatus&&);
  LaneStatus& operator=(LaneStatus&&);
  ~LaneStatus();

  std::string lane;
  std::string execution_id;
  LaneRunStatus status = LaneRunStatus::kRunning;
  // The run's escalation_trigger while it is paused on an escalation.
  std::optional<std::string> escalation;
  // The pause's input_type while it waits for the user.
  std::optional<std::string> input_type;
  // An accepted Wheel pause or Resume echoes the browser's request ID.
  std::optional<std::string> control_request_id;
  // Only the exact browser target of a secure-fill handoff, when available.
  std::optional<std::string> handoff_target_id;
  // Set only while a browser submission card is open. needs_user and
  // browser_handoff do not fill this in.
  std::optional<std::string> submission_request_id;
  // The attention item (approval or HITL request) this run is waiting on,
  // scoped to this exact run. Absent means no verified link, so a surface
  // opens the general attention list rather than guessing an item.
  std::optional<std::string> pending_item_id;
  // The peer's name when another device or person drives this run (contract
  // v1 §4.5). Absent means this engine drives it, so the wheel shows You,
  // Magican or Needs you as before.
  std::optional<std::string> peer;
  // Present only when the verified engine projects the exact admitted peer
  // grant. A display name alone never enables takeover.
  std::optional<PeerGrant> peer_grant;
};

// Display-only classification of a pointer command's CDP subtype.
enum class LanePointerEvent { kMove, kDrag, kPress, kRelease, kWheel };

// One command a scoped client sent to a tab it owns, as the overlay and the
// trace see it.
struct LaneCommand {
  LaneCommand();
  LaneCommand(const LaneCommand&);
  LaneCommand& operator=(const LaneCommand&);
  LaneCommand(LaneCommand&&);
  LaneCommand& operator=(LaneCommand&&);
  ~LaneCommand();

  std::string lane;
  TabKey tab = 0;
  // Changes each time a client attaches to the tab (LaneObservers::
  // NextGeneration), so late replies of an earlier attachment can be told
  // apart.
  int generation = 0;
  uint64_t trace_epoch = 0;
  std::string work_receipt_epoch;
  std::string_view work_action;
  // Set for a command on one of the tab's OOPIF child sessions.
  std::optional<std::string> child_session;
  // Unique in the browser; pairs OnLaneCommandWillDispatch with
  // OnLaneCommandCompleted.
  int64_t command_id = 0;
  std::string method;
  std::optional<LanePointerEvent> pointer_event;
  bool key_release = false;
  // params.x and params.y, when both are finite numbers.
  std::optional<gfx::PointF> point;
  // params.clip or params.rect ({x, y, width, height}), when all four are
  // finite numbers.
  std::optional<gfx::RectF> rect;
  // Page.navigate's url.
  std::optional<std::string> navigate_url;
};

// Copies bounded geometry and display categories, plus the navigation URL.
void FillCommandDetails(const base::DictValue& params, LaneCommand& command);

// Observers must not change lane ownership or connections, or close tabs,
// synchronously from these calls: they run inside the registry's and the
// session's own updates.
class LaneStatusObserver : public base::CheckedObserver {
 public:
  // Magician pushed `status` for a granted lane.
  virtual void OnLaneStatusChanged(const LaneStatus& status) {}
  // The lane's status is gone: Magician's control connection closed the
  // lane (contract v1 §4.4). Called once per stored status.
  virtual void OnLaneStatusCleared(const std::string& lane) {}
  // Authority ended. The last status remains stored until control closeLane.
  virtual void OnLaneRevoked(const std::string& lane) {}
  // A grant opens a new run or reopens an ended one.
  virtual void OnLaneRunOpened(const std::string& lane) {}
  // The lane's live (scoped) connection count changed. Reaching 0 is the
  // extension's session_ended (cdp_proxy.rs:1107-1142): the overlay stays
  // only while the run is paused or waiting (background.js:674-717).
  virtual void OnLaneConnectionsChanged(const std::string& lane, int live) {}
  // `tab` joined `lane` (created, bound or a claimed popup), or left its lane
  // (`lane` empty).
  virtual void OnTabLaneChanged(TabKey tab,
                                const std::optional<std::string>& lane) {}
  // The control connection ended the run, even if it never pushed a status.
  virtual void OnLaneRunEnded(const std::string& lane) {}
  // An owned tab's separate user-control restriction changed.
  virtual void OnTabControlChanged(TabKey tab) {}

 protected:
  ~LaneStatusObserver() override = default;
};

// Only scoped connections' commands and events on owned tabs are reported,
// after initial method and authority checks. A command can be cancelled by
// the final dispatch fence if a callback changes authority. This excludes
// the browser's own commands (the attach bootstrap, Runtime.enable on OOPIF
// children). A client command sent under an internal id (a filtered cookie
// read) is reported.
class LaneCommandObserver : public base::CheckedObserver {
 public:
  // An accepted command, just before it goes to the tab.
  virtual void OnLaneCommandWillDispatch(const LaneCommand& command) {}
  // Its reply arrived. `error` is the reply's error message, or the
  // exception's for a Runtime.evaluate that threw: what the client sees as
  // an error. A command whose tab detaches first gets no call, and nor does
  // one whose id the client reused before its reply.
  virtual void OnLaneCommandCompleted(const LaneCommand& command,
                                      const std::optional<std::string>& error) {
  }
  // An event the lane's client receives on `tab`, after the cookie-scope and
  // world filters. `params` is valid only during the call.
  virtual void OnLaneEvent(const std::string& lane,
                           TabKey tab,
                           int generation,
                           const std::optional<std::string>& child_session,
                           std::string_view method,
                           const base::DictValue& params) {}

 protected:
  ~LaneCommandObserver() override = default;
};

// Where a lane's trace frames go: its observer connection (contract v1 §4.8,
// §5.3). X1's trace source sends through LaneObservers::SendTraceFrame.
class LaneTraceSink {
 public:
  // One §5.3 frame (Magican.traceEvent, traceCommand, traceLifecycle,
  // traceGap).
  virtual void SendTraceFrame(std::string_view method,
                              base::DictValue params) = 0;
  // The observation of `lane` ends. With `end_marker`, Magican.traceEnd
  // {lane} goes out after every earlier frame; the connection then closes.
  // Without it, it closes, which Magician records as a gap.
  virtual void EndTrace(const std::string& lane, bool end_marker) = 0;

 protected:
  virtual ~LaneTraceSink() = default;
};

// Holds the observers and the lanes' pushed status. Owned by LaneRegistry,
// which reports ownership and connection changes; the automation session
// reports commands and events.
class LaneObservers {
 public:
  LaneObservers();
  LaneObservers(const LaneObservers&) = delete;
  LaneObservers& operator=(const LaneObservers&) = delete;
  ~LaneObservers();

  void AddStatusObserver(LaneStatusObserver* observer);
  void RemoveStatusObserver(LaneStatusObserver* observer);
  void AddCommandObserver(LaneCommandObserver* observer);
  void RemoveCommandObserver(LaneCommandObserver* observer);
  // Lets the session skip building reports nobody reads.
  bool HasCommandObservers() const;

  // Stores `status` as the lane's current one and tells the observers.
  void SetStatus(LaneStatus status);
  // The lane's current status, if Magician pushed one.
  const LaneStatus* GetStatus(const std::string& lane) const;
  // Forgets the lane's status; observers hear of it only if there was one.
  void ClearStatus(const std::string& lane);
  // Runs when a lane's pending attention item, or whether it is waiting on the
  // user, changes (a status, a cleared status). It carries no lane or item: a
  // surface re-reads GetStatus. Safe to hold past this object; the
  // subscription just stops.
  base::CallbackListSubscription AddPendingItemObserver(
      base::RepeatingClosure callback);
  // What a "needs you" surface shows of a status: its attention item, only
  // while the run waits on the user (waiting_user) or sits on a paused
  // escalation. Both rows carry the engine's current id; any other status, or a
  // missing id, shows nothing.
  static std::optional<std::string> ShownPendingItem(const LaneStatus* status);

  void NotifyLaneRevoked(const std::string& lane);
  void NotifyLaneRunOpened(const std::string& lane);
  void NotifyConnectionsChanged(const std::string& lane, int live);
  void NotifyTabLaneChanged(TabKey tab, const std::optional<std::string>& lane);
  void NotifyLaneRunEnded(const std::string& lane);
  void NotifyTabControlChanged(TabKey tab);

  // Contract v1 §4.8: one observer per lane. `sink` replaces an earlier
  // one, which ends without traceEnd.
  void SetTraceSink(const std::string& lane, LaneTraceSink* sink);
  // `sink` is going away.
  void RemoveTraceSink(LaneTraceSink* sink);
  // Scoped sources discard capture state as soon as their sink ends.
  base::CallbackListSubscription RegisterTraceStoppedCallback(
      base::RepeatingCallback<void(const std::string&)> callback);
  bool IsObserved(const std::string& lane) const;
  uint64_t CurrentTraceEpoch(const std::string& lane) const;
  // Sends a frame to the lane's observer, if it has one.
  void SendTraceFrame(const std::string& lane,
                      std::string_view method,
                      base::DictValue params);
  // Ends the lane's observation (Magician's closeLane with `end_marker`,
  // revokeLane without).
  void EndTrace(const std::string& lane, bool end_marker);
  // A response-body request is an internal CDP call. A terminal traceEnd
  // waits for its bounded completion so the body frame remains ordered first.
  uint64_t BeginTraceBody(const std::string& lane);
  void CompleteTraceBody(const std::string& lane, uint64_t trace_epoch);
  void SendTraceFrameForEpoch(const std::string& lane,
                              uint64_t trace_epoch,
                              std::string_view method,
                              base::DictValue params);

  int64_t NextCommandId() { return next_command_id_++; }
  int NextGeneration() { return next_generation_++; }
  void NotifyCommandWillDispatch(const LaneCommand& command);
  void NotifyCommandCompleted(const LaneCommand& command,
                              const std::optional<std::string>& error);
  void NotifyEvent(const std::string& lane,
                   TabKey tab,
                   int generation,
                   const std::optional<std::string>& child_session,
                   std::string_view method,
                   const base::DictValue& params);

 private:
  struct PendingTraceEnd {
    std::unique_ptr<base::OneShotTimer> timer;
    uint64_t trace_epoch = 0;
  };
  void FinishDeferredTraceEnd(const std::string& lane, uint64_t trace_epoch);
  void OnTraceBodyDeadline(const std::string& lane, uint64_t trace_epoch);

  base::ObserverList<LaneStatusObserver> status_observers_;
  base::ObserverList<LaneCommandObserver> command_observers_;
  std::map<std::string, LaneStatus> statuses_;
  base::RepeatingClosureList pending_item_callbacks_;
  std::map<std::string, raw_ptr<LaneTraceSink>> trace_sinks_;
  std::map<std::string, size_t> pending_trace_bodies_;
  std::map<std::string, PendingTraceEnd> deferred_trace_ends_;
  std::map<std::string, uint64_t> trace_epochs_;
  base::RepeatingCallbackList<void(const std::string&)> trace_stopped_;
  int64_t next_command_id_ = 1;
  int next_generation_ = 1;
  uint64_t next_trace_epoch_ = 1;
  base::WeakPtrFactory<LaneObservers> weak_factory_{this};
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_LANE_OBSERVERS_H_
