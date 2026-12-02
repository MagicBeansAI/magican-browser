// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EDGE_EDGE_BROWSER_CONTROL_H_
#define CHROME_BROWSER_MAGICAN_EDGE_EDGE_BROWSER_CONTROL_H_

#include <compare>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/auto_reset.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "chrome/browser/magican/automation/client_identity.h"
#include "chrome/browser/magican/automation/private_endpoint.h"
#include "chrome/browser/magican/edge/edge_protocol.h"

class Profile;

namespace magican::edge {

class EdgeRpcChannel;

// Gap 5: native remote browser control for a paired Edge engine, in the
// browser process behind EdgeService, with no local Magician
// (plans/work/out/design-X1-gap5-edge-lane.md, C1 approvals 15:05, 15:25 and
// 17:10). Each (engine, workspace, paired device, connection generation,
// capability generation, execution ID, epoch) maps to one fresh lane of the
// regular automation profile. The lane is granted, closed and revoked on a
// private control endpoint, and driven on a private scoped endpoint that
// alone holds its token. Both are the automation server's own socket pairs
// (AutomationServer::OpenPrivateEndpoint), so the lane gets exactly the
// local lanes' method policy. The token, real target and session IDs, the
// lane ID and every endpoint stay in the browser. UI thread.
class EdgeBrowserControl {
 public:
  // What the browser provides; tests substitute it.
  class Environment {
   public:
    virtual ~Environment() = default;
    // The automation host serves the profile this Edge service belongs to
    // (the pinned startup profile, contract v1 decision C1).
    virtual bool ProfilePinned() = 0;
    // A new private endpoint with `role`, or null when automation is off.
    virtual std::unique_ptr<automation::PrivateEndpoint> OpenEndpoint(
        automation::InternalRole role) = 0;
  };

  using Reply = base::OnceCallback<void(std::optional<base::Value> payload,
                                        std::string error_code)>;

  // The mapping key (C1, 2 Dec 15:05). A lane serves exactly one value.
  struct LaneKey {
    std::string engine;
    std::string workspace;
    std::string device;
    std::string session_id;
    uint64_t session_generation = 0;
    uint64_t capability_generation = 0;
    std::string execution_id;
    uint64_t execution_epoch = 0;

    friend auto operator<=>(const LaneKey&, const LaneKey&) = default;
  };
  static LaneKey KeyFor(std::string_view engine, const Invocation& invocation);

  // One admitted call. Destroying it drops the call: its reply never runs,
  // and a queued operation never starts.
  class CallHandle {
   public:
    CallHandle(const CallHandle&) = delete;
    CallHandle& operator=(const CallHandle&) = delete;
    ~CallHandle();

   private:
    friend class EdgeBrowserControl;
    CallHandle(base::WeakPtr<EdgeBrowserControl> owner,
               uint64_t operation,
               Reply reply);
    // Runs the reply. May destroy `this`.
    void Complete(std::optional<base::Value> payload, std::string error_code);

    base::WeakPtr<EdgeBrowserControl> owner_;
    const uint64_t operation_;
    Reply reply_;
    base::WeakPtrFactory<CallHandle> weak_factory_{this};
  };

  // Error codes in browser.control results. They name no lane, target,
  // session or endpoint.
  static constexpr std::string_view kUnavailable = "host_capability_unavailable";
  static constexpr std::string_view kCapacity = "host_capacity_reached";
  static constexpr std::string_view kLaneClosed = "browser_lane_closed";
  static constexpr std::string_view kStaleExecution =
      "browser_execution_stale";
  static constexpr std::string_view kUnsupported =
      "browser_operation_not_supported";

  // At most this many lanes at once, this many calls waiting or running on
  // one lane (the legacy browser.cdp in-flight limit; calls on different
  // targets of a lane run in parallel, C1 19:50), and this many calls
  // admitted to one lane in any second. Frame sizes are the capability's
  // request and response limits, enforced by the Edge protocol.
  static constexpr size_t kMaxLanes = 8;
  static constexpr size_t kMaxCallsPerLane = 8;
  static constexpr size_t kMaxCallsPerSecond = 30;
  // Executions whose epoch high-water mark is kept. One with a live lane is
  // never forgotten; others go least recently used first, and with none
  // such a new execution is refused (X3 r2 I1). Also how long a cancelled
  // call's pending attach may hold its target before the lane is ended
  // instead.
  static constexpr size_t kMaxExecutions = 512;
  static constexpr base::TimeDelta kAttachCleanupTimeout = base::Seconds(10);

  // `readiness_changed` runs whenever IsReady() may have changed. It never
  // runs inside Activate, Deactivate or Start.
  EdgeBrowserControl(std::unique_ptr<Environment> environment,
                     base::RepeatingClosure readiness_changed);
  EdgeBrowserControl(const EdgeBrowserControl&) = delete;
  EdgeBrowserControl& operator=(const EdgeBrowserControl&) = delete;
  // Closes and revokes every lane on the control endpoint, which delivers
  // what it queued before it closes.
  ~EdgeBrowserControl();

  // Gap 2's fence (G2, wt/cutover-gaps): a control closeLane refuses new
  // targets on the lane and cuts its other scoped sessions. Native remote
  // control is advertised only when it is compiled in: this is a
  // compile-time test for that change's AutomationHost::CutScopedSessions
  // and LaneRegistry::EndedRunKeepTabs, false until it is merged, and false
  // again if they are ever renamed (fail closed).
  static bool RunEndFencePresent();
  static base::AutoReset<std::optional<bool>> OverrideRunEndFenceForTesting(
      bool present);

  // The capability EdgeService advertises while it may.
  static Capability Descriptor(uint64_t generation);

  // The paired Edge session is up: open the private control endpoint (and
  // retry while automation is not serving). `lease` is the session's lease,
  // the idle time a lane outlives its last grant. `server_clock_offset_ms`
  // is the server's clock minus the browser's at admission: grant times are
  // the server's, and are read on the browser's clock through it, so a lane
  // ends when the server reckons it ends (X3 r3 I3).
  void Activate(base::TimeDelta lease, int64_t server_clock_offset_ms = 0);
  // The session is gone: every lane is closed and revoked, and the control
  // endpoint closes.
  void Deactivate();
  // The control endpoint has said hello, so lanes can be granted and
  // revoked, and the automation host serves this profile.
  bool IsReady() const;

  // Starts one browser.control call EdgeService admitted. The reply always
  // runs later, never inside Start, unless the handle is destroyed first.
  std::unique_ptr<CallHandle> Start(std::string_view engine,
                                    const Invocation& invocation,
                                    Reply reply);
  // Ends every lane, answering their waiting calls with kLaneClosed.
  void TearDownAll();
  // The server's execution_cancel (C1, 2 Dec, X3 r1 I6): ends the lanes of
  // `execution_id` up to `epoch` on this engine, workspace and device, and
  // refuses those epochs from now on.
  void CancelExecution(std::string_view engine,
                       std::string_view workspace,
                       std::string_view device,
                       std::string_view execution_id,
                       uint64_t epoch);

  size_t lane_count_for_testing() const { return lanes_.size(); }

 private:
  struct Operation;
  struct Lane;
  struct Cleanup;
  // The epoch fence (X3 r1 I1): per execution, independent of lanes.
  struct ExecutionKey {
    std::string engine;
    std::string workspace;
    std::string device;
    std::string execution_id;
    friend auto operator<=>(const ExecutionKey&,
                            const ExecutionKey&) = default;
  };
  struct EpochMark {
    uint64_t epoch = 0;
    // The execution was cancelled at `epoch`: that epoch is refused too.
    bool cancelled = false;
    uint64_t touched = 0;
  };
  static ExecutionKey ExecutionOf(const LaneKey& key);
  enum class Admission { kAdmitted, kStale, kFull };
  // Admits `epoch` for `execution` and raises its high-water mark. kStale
  // for an older epoch, or the cancelled one; kFull when no mark could be
  // made for a new execution.
  Admission AdmitEpoch(const ExecutionKey& execution, uint64_t epoch);
  // The mark for `execution`, made if missing (with any live lane's epoch
  // as its floor). Null when the table is full of executions with lanes.
  EpochMark* MarkFor(const ExecutionKey& execution);
  bool HasLiveLane(const ExecutionKey& execution) const;
  // Whether `key`'s epoch is still the execution's live one.
  bool EpochCurrent(const LaneKey& key) const;
  void TouchEpoch(EpochMark& mark);
  using RpcReply = base::OnceCallback<void(std::optional<base::DictValue>)>;

  void OpenControl();
  void OnControlHello(std::optional<base::DictValue> reply);
  void OnControlClosed();
  void ScheduleControlRetry();

  Lane* FindLane(const LaneKey& key);
  Lane* FindLaneById(const std::string& lane_id);
  Lane* CreateLane(const LaneKey& key);
  void OnLaneGranted(std::string lane_id, std::optional<base::DictValue> reply);
  void OnWorkerHello(std::string lane_id, std::optional<base::DictValue> reply);
  void OnWorkerClosed(std::string lane_id);
  void ExtendLane(Lane& lane, int64_t grant_expires_at_ms);
  void OnLaneExpired(std::string lane_id);
  // Ends `lane_id`'s lane: its waiting calls get `error_code`, its scoped
  // endpoint closes, and the control endpoint closes and revokes it.
  void TearDown(const std::string& lane_id, std::string_view error_code);

  void Enqueue(Lane& lane, std::unique_ptr<Operation> operation);
  void PumpSoon(const std::string& lane_id);
  void Pump(std::string lane_id);
  // The tunnel. `targets` is the lane's own scoped Target.getTargets.
  // `command` sends one CDP method under exactly the lane's policy: at the
  // browser level, or on a session attached for this one command and
  // detached after it, as the legacy per-command connection did.
  void Execute(Lane& lane, Operation& operation);
  // Sends on the lane's scoped endpoint. A `forgettable` reply is dropped
  // when the operation ends; the others still run, so a session that
  // attached late is detached.
  // Returns the command's id, or 0 when nothing was sent.
  int SendOnWorker(Lane& lane,
                   Operation& operation,
                   std::string_view method,
                   base::DictValue params,
                   const std::string* session_id,
                   RpcReply reply,
                   bool forgettable);
  void OnTargets(std::string lane_id,
                 uint64_t operation,
                 std::optional<base::DictValue> reply);
  void OnBrowserCommand(std::string lane_id,
                        uint64_t operation,
                        std::optional<base::DictValue> reply);
  void OnAttached(std::string lane_id,
                  uint64_t operation,
                  std::optional<base::DictValue> reply);
  void OnPageCommand(std::string lane_id,
                     uint64_t operation,
                     std::optional<base::DictValue> reply);
  void DetachSession(Lane& lane, const std::string& session_id);
  // Takes a running operation off `lane`: drops the replies it may drop,
  // detaches its session, and frees its target. If its attach is still on
  // its way, the target stays held until the attach resolves (then its
  // session is detached first) or kAttachCleanupTimeout ends the lane (X3
  // r1 I2).
  void Retire(Lane& lane, std::unique_ptr<Operation> operation);
  // A held attach resolved: detach `session` (if any), then free the target.
  // False when `operation` holds no cleanup.
  bool ResolveCleanup(Lane& lane,
                      uint64_t operation,
                      const std::string* session);
  void OnCleanupTimeout(std::string lane_id, uint64_t operation);
  static void OnVersion(base::WeakPtr<CallHandle> answer,
                        std::optional<base::DictValue> reply);
  // A per-call timeout fails only that call (C1 19:50): its late reply is
  // dropped and its session detached; the lane stays.
  void OnOperationDeadline(std::string lane_id, uint64_t operation);
  // The running operation `operation` of `lane`, or null.
  Operation* Running(Lane& lane, uint64_t operation);
  // Answers `operation`, one of `lane_id`'s running operations, and starts
  // what it held back.
  void Finish(const std::string& lane_id,
              uint64_t operation,
              std::optional<base::Value> payload,
              std::string_view error_code);
  void DropOperation(uint64_t operation);

  // Answers `handle` later, unless it is destroyed first.
  static void ReplyLater(base::WeakPtr<CallHandle> handle,
                         std::optional<base::Value> payload,
                         std::string_view error_code);

  const std::unique_ptr<Environment> environment_;
  const base::RepeatingClosure readiness_changed_;
  bool active_ = false;
  base::TimeDelta lease_;
  int64_t server_clock_offset_ms_ = 0;
  std::unique_ptr<EdgeRpcChannel> control_;
  bool control_ready_ = false;
  base::OneShotTimer control_retry_;
  std::map<LaneKey, std::unique_ptr<Lane>> lanes_;
  // Which lane each waiting or running operation is on.
  std::map<uint64_t, std::string> operation_lanes_;
  std::map<ExecutionKey, EpochMark> epochs_;
  uint64_t epoch_touches_ = 0;
  uint64_t next_operation_ = 1;
  base::WeakPtrFactory<EdgeBrowserControl> weak_factory_{this};
};

// The browser's Environment for `profile`: automation's private endpoints.
std::unique_ptr<EdgeBrowserControl::Environment>
CreateBrowserControlEnvironment(Profile& profile);

}  // namespace magican::edge

#endif  // CHROME_BROWSER_MAGICAN_EDGE_EDGE_BROWSER_CONTROL_H_
