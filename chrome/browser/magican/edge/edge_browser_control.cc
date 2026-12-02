// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_browser_control.h"

#include <algorithm>
#include <deque>
#include <limits>
#include <set>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/ptr_util.h"
#include "base/memory/raw_ref.h"
#include "base/strings/strcat.h"
#include "base/task/sequenced_task_runner.h"
#include "base/uuid.h"
#include "chrome/browser/magican/automation/automation_service.h"
#include "chrome/browser/magican/automation/automation_session.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/automation/lane_registry.h"
#include "chrome/browser/magican/automation/method_policy.h"
#include "chrome/browser/magican/edge/edge_cdp_tunnel.h"
#include "chrome/browser/profiles/profile.h"

namespace magican::edge {

namespace {

// While automation is not serving yet (or stopped), the control endpoint is
// tried again this often.
constexpr auto kControlRetry = base::Seconds(10);
// Shown as the lane's task group title ("✱ Remote", contract v1 §4.1).
constexpr char kLaneLabel[] = "Remote";

// The legacy browser.cdp limits (Desktop edge_dispatch.rs:29-30, :118).
constexpr size_t kMaxRequestBytes = 1024 * 1024;
constexpr size_t kMaxResponseBytes = 8 * 1024 * 1024;
constexpr int kMaxInFlight = 8;

int64_t UnixMillis() {
  return base::Time::Now().InMillisecondsSinceUnixEpoch();
}

// True only when G2's Gap 2 change is compiled in: a control closeLane cuts
// the lane's scoped sessions (AutomationHost::CutScopedSessions) and the
// ended run refuses new targets (LaneRegistry::EndedRunKeepTabs records
// it). A requires-expression in a template, so a missing member makes it
// false instead of an error.
template <typename Host, typename Registry>
constexpr bool kHasRunEndFence =
    requires(Host& host, Registry& registry, const std::string& lane) {
      host.CutScopedSessions(lane);
      registry.EndedRunKeepTabs(lane);
    };

constinit std::optional<bool> g_run_end_fence_override;

// Calls on the same target run one at a time, so one command's attach and
// detach never interleave with another's on that target; everything not
// aimed at one target shares the browser key.
std::string SerialKey(std::string_view operation, const base::Value& payload) {
  if (operation == "command") {
    base::expected<TunnelCommand, std::string_view> command =
        ParseTunnelCommand(payload);
    if (command.has_value()) {
      if (command->page) {
        return base::StrCat({"t:", command->target});
      }
      if (const std::string* target = command->params.FindString("targetId")) {
        return base::StrCat({"t:", *target});
      }
    }
  }
  return "browser";
}

bool SameExecution(const EdgeBrowserControl::LaneKey& left,
                   const EdgeBrowserControl::LaneKey& right) {
  return left.engine == right.engine && left.workspace == right.workspace &&
         left.device == right.device && left.session_id == right.session_id &&
         left.session_generation == right.session_generation &&
         left.execution_id == right.execution_id;
}

class AutomationEnvironment : public EdgeBrowserControl::Environment {
 public:
  explicit AutomationEnvironment(Profile& profile) : profile_(profile) {}

  bool ProfilePinned() override {
    automation::BrowserAutomationHost* host =
        automation::GetBrowserAutomationHost();
    return host && host->GetAutomationProfile() == &profile_.get();
  }

  std::unique_ptr<automation::PrivateEndpoint> OpenEndpoint(
      automation::InternalRole role) override {
    return automation::CreatePrivateEndpoint(
        automation::OpenPrivateEndpoint(role));
  }

 private:
  const raw_ref<Profile> profile_;
};

}  // namespace

// JSON-RPC over one private endpoint: ids, replies, and nothing else. Events
// (no id) are dropped: the remote engine's legacy contract has none, and the
// browser keeps no buffer of them. When the endpoint closes, every reply
// still owed runs with nullopt, then `closed` runs.
class EdgeRpcChannel {
 public:
  using ReplyCallback =
      base::OnceCallback<void(std::optional<base::DictValue>)>;

  EdgeRpcChannel(std::unique_ptr<automation::PrivateEndpoint> endpoint,
                 base::OnceClosure closed)
      : endpoint_(std::move(endpoint)), closed_callback_(std::move(closed)) {}
  EdgeRpcChannel(const EdgeRpcChannel&) = delete;
  EdgeRpcChannel& operator=(const EdgeRpcChannel&) = delete;
  ~EdgeRpcChannel() = default;

  void Start() {
    endpoint_->Start(base::BindRepeating(&EdgeRpcChannel::OnMessage,
                                         weak_factory_.GetWeakPtr()),
                     base::BindOnce(&EdgeRpcChannel::OnClosed,
                                    weak_factory_.GetWeakPtr()));
  }

  // Sends one command. Returns its id, or 0 when nothing was sent (the
  // endpoint is closing; `closed` follows).
  int Call(std::string_view method,
           base::DictValue params,
           const std::string* session_id,
           ReplyCallback reply) {
    if (closed_) {
      return 0;
    }
    const int id = next_id_;
    next_id_ = next_id_ == std::numeric_limits<int>::max() ? 1 : next_id_ + 1;
    base::DictValue message;
    message.Set("id", id);
    message.Set("method", method);
    message.Set("params", std::move(params));
    if (session_id) {
      message.Set("sessionId", *session_id);
    }
    std::optional<std::string> json = base::WriteJsonWithOptions(
        message, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
    if (!json || !endpoint_->Send(*json)) {
      return 0;
    }
    pending_[id] = std::move(reply);
    return id;
  }

  // The reply to `id` is no longer wanted.
  void Forget(int id) { pending_.erase(id); }

 private:
  void OnMessage(std::string message) {
    std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(
        message, base::JSON_REPLACE_INVALID_CHARACTERS);
    if (!parsed) {
      return;
    }
    const std::optional<int> id = parsed->FindInt("id");
    if (!id) {
      return;
    }
    auto pending = pending_.find(*id);
    if (pending == pending_.end()) {
      return;
    }
    ReplyCallback reply = std::move(pending->second);
    pending_.erase(pending);
    // May destroy `this`.
    std::move(reply).Run(std::move(*parsed));
  }

  void OnClosed() {
    if (closed_) {
      return;
    }
    closed_ = true;
    // Locals: each callback may destroy `this`.
    std::map<int, ReplyCallback> pending = std::move(pending_);
    pending_.clear();
    base::OnceClosure closed = std::move(closed_callback_);
    for (auto& [id, reply] : pending) {
      std::move(reply).Run(std::nullopt);
    }
    if (closed) {
      std::move(closed).Run();
    }
  }

  std::unique_ptr<automation::PrivateEndpoint> endpoint_;
  base::OnceClosure closed_callback_;
  std::map<int, ReplyCallback> pending_;
  int next_id_ = 1;
  bool closed_ = false;
  base::WeakPtrFactory<EdgeRpcChannel> weak_factory_{this};
};

struct EdgeBrowserControl::Operation {
  uint64_t id = 0;
  std::string operation;
  base::Value payload;
  // The payload as JSON: with the key and operation, what a replay matches.
  std::string payload_json;
  int64_t deadline_ms = 0;
  std::string idempotency_key;
  base::WeakPtr<CallHandle> handle;
  // While running: the deadline, and the replies it may drop.
  base::OneShotTimer deadline;
  std::vector<int> pending_rpcs;
  // What it is serialized on (C1 19:50): "t:<handle>" for a call on one
  // target (a page command, or a browser-level one naming a targetId), else
  // "browser". Calls with different keys run in parallel.
  std::string serial;
  // A command: its method, whether it goes to a page session, its params
  // (real IDs, for a page command until its attach comes back), the session
  // attached for it, and the attach still on its way (0 when none).
  std::string method;
  bool page = false;
  base::DictValue params;
  std::optional<std::string> session;
  int attach_rpc = 0;
  // The real target ID this call works on, pinned in the lane's handle
  // table until the call retires, so its reply is shaped with its alias
  // (X3 r3 I2). Empty when none.
  std::string pinned;
};

// A retired operation whose attach is still on its way: it holds its
// target until the attach resolves or the timer ends the lane.
struct EdgeBrowserControl::Cleanup {
  std::string serial;
  base::OneShotTimer timer;
};

struct EdgeBrowserControl::Lane {
  LaneKey key;
  // "magican-edge:<random>". Never leaves the browser.
  std::string id;
  // The scoped endpoint, once the grant came back.
  std::unique_ptr<EdgeRpcChannel> worker;
  // The scoped endpoint said hello: operations may run.
  bool ready = false;
  std::deque<std::unique_ptr<Operation>> queue;
  // By operation id, and the serial keys they hold.
  std::map<uint64_t, std::unique_ptr<Operation>> running;
  std::set<std::string> busy;
  // Unix ms. The lane ends then unless a newer grant extends it.
  int64_t expires_at_ms = 0;
  base::OneShotTimer expiry;
  // Lane-relative handles: the remote engine never sees a real ID.
  HandleTable handles;
  RateWindow rate{kMaxCallsPerSecond, base::Seconds(1)};
  ReplayCache replays;
  std::map<uint64_t, std::unique_ptr<Cleanup>> cleanups;
};

// static
bool EdgeBrowserControl::RunEndFencePresent() {
  return g_run_end_fence_override.value_or(
      kHasRunEndFence<automation::AutomationHost, automation::LaneRegistry>);
}

// static
base::AutoReset<std::optional<bool>>
EdgeBrowserControl::OverrideRunEndFenceForTesting(bool present) {
  return base::AutoReset<std::optional<bool>>(&g_run_end_fence_override,
                                              present);
}

// static
Capability EdgeBrowserControl::Descriptor(uint64_t generation) {
  // The legacy operations, sorted.
  return Capability{std::string(kBrowserControl),
                    generation,
                    {"command", "health", "targets", "version"},
                    kMaxRequestBytes,
                    kMaxResponseBytes,
                    kMaxInFlight};
}

// static
EdgeBrowserControl::LaneKey EdgeBrowserControl::KeyFor(
    std::string_view engine,
    const Invocation& invocation) {
  LaneKey key;
  key.engine = std::string(engine);
  key.workspace = invocation.workspace_id;
  key.device = invocation.device_id;
  key.session_id = invocation.session_id;
  key.session_generation = invocation.session_generation;
  key.capability_generation = invocation.capability_generation;
  key.execution_id = invocation.execution_id;
  key.execution_epoch = invocation.execution_epoch;
  return key;
}

EdgeBrowserControl::CallHandle::CallHandle(
    base::WeakPtr<EdgeBrowserControl> owner,
    uint64_t operation,
    Reply reply)
    : owner_(std::move(owner)),
      operation_(operation),
      reply_(std::move(reply)) {}

EdgeBrowserControl::CallHandle::~CallHandle() {
  if (owner_) {
    owner_->DropOperation(operation_);
  }
}

void EdgeBrowserControl::CallHandle::Complete(
    std::optional<base::Value> payload,
    std::string error_code) {
  if (reply_) {
    // May destroy `this` (EdgeService erases the call).
    std::move(reply_).Run(std::move(payload), std::move(error_code));
  }
}

EdgeBrowserControl::EdgeBrowserControl(
    std::unique_ptr<Environment> environment,
    base::RepeatingClosure readiness_changed)
    : environment_(std::move(environment)),
      readiness_changed_(std::move(readiness_changed)) {}

EdgeBrowserControl::~EdgeBrowserControl() {
  active_ = false;
  // Queued on the control endpoint, which delivers them before it closes.
  TearDownAll();
}

void EdgeBrowserControl::Activate(base::TimeDelta lease,
                                  int64_t server_clock_offset_ms) {
  active_ = true;
  lease_ = lease;
  server_clock_offset_ms_ = server_clock_offset_ms;
  if (!control_ && !control_retry_.IsRunning()) {
    OpenControl();
  }
}

void EdgeBrowserControl::Deactivate() {
  active_ = false;
  control_retry_.Stop();
  TearDownAll();
  control_.reset();
  control_ready_ = false;
}

bool EdgeBrowserControl::IsReady() const {
  return control_ready_ && environment_->ProfilePinned();
}

void EdgeBrowserControl::OpenControl() {
  if (!active_ || control_) {
    return;
  }
  std::unique_ptr<automation::PrivateEndpoint> endpoint =
      environment_->OpenEndpoint(automation::InternalRole::kEdgeControl);
  if (!endpoint) {
    ScheduleControlRetry();
    return;
  }
  control_ = std::make_unique<EdgeRpcChannel>(
      std::move(endpoint), base::BindOnce(&EdgeBrowserControl::OnControlClosed,
                                          weak_factory_.GetWeakPtr()));
  control_->Start();
  base::DictValue hello;
  hello.Set("protocol", 0);
  hello.Set("client", "magician");
  hello.Set("lane", base::Value());
  control_->Call(automation::kHelloMethod, std::move(hello), nullptr,
                 base::BindOnce(&EdgeBrowserControl::OnControlHello,
                                weak_factory_.GetWeakPtr()));
}

void EdgeBrowserControl::OnControlHello(std::optional<base::DictValue> reply) {
  if (!reply) {
    // The endpoint closed; OnControlClosed follows.
    return;
  }
  if (!reply->FindDict("result")) {
    // Refused: close it and try again later.
    control_.reset();
    ScheduleControlRetry();
    return;
  }
  control_ready_ = true;
  readiness_changed_.Run();
}

void EdgeBrowserControl::OnControlClosed() {
  const bool was_ready = control_ready_;
  control_ready_ = false;
  // The server's side ends every lane this endpoint still held when it went
  // away: a control closeLane (its tabs close, the run ends, with Gap 2 its
  // scoped sessions are cut) and a revoke (AutomationSession::EndEdgeLanes,
  // X3 r1 I5). Only local state is left.
  TearDownAll();
  control_.reset();
  ScheduleControlRetry();
  if (was_ready) {
    readiness_changed_.Run();
  }
}

void EdgeBrowserControl::ScheduleControlRetry() {
  if (active_) {
    control_retry_.Start(FROM_HERE, kControlRetry, this,
                         &EdgeBrowserControl::OpenControl);
  }
}

EdgeBrowserControl::Lane* EdgeBrowserControl::FindLane(const LaneKey& key) {
  auto it = lanes_.find(key);
  return it == lanes_.end() ? nullptr : it->second.get();
}

EdgeBrowserControl::Lane* EdgeBrowserControl::FindLaneById(
    const std::string& lane_id) {
  for (auto& [key, lane] : lanes_) {
    if (lane->id == lane_id) {
      return lane.get();
    }
  }
  return nullptr;
}

std::unique_ptr<EdgeBrowserControl::CallHandle> EdgeBrowserControl::Start(
    std::string_view engine,
    const Invocation& invocation,
    Reply reply) {
  const uint64_t operation_id = next_operation_++;
  auto handle = base::WrapUnique(new CallHandle(
      weak_factory_.GetWeakPtr(), operation_id, std::move(reply)));
  const base::WeakPtr<CallHandle> answer = handle->weak_factory_.GetWeakPtr();
  if (!IsReady()) {
    ReplyLater(answer, std::nullopt, kUnavailable);
    return handle;
  }
  const std::string& operation = invocation.operation;
  if (operation == "health") {
    base::DictValue health;
    health.Set("status", "ok");
    health.Set("transport", "native");
    ReplyLater(answer, base::Value(std::move(health)), {});
    return handle;
  }
  if (operation == "version") {
    // The scoped session's static Browser.getVersion answer, through the
    // control endpoint: no lane is needed.
    if (!control_->Call("Browser.getVersion", base::DictValue(), nullptr,
                        base::BindOnce(&EdgeBrowserControl::OnVersion,
                                       answer))) {
      ReplyLater(answer, std::nullopt, kUnavailable);
    }
    return handle;
  }
  if (operation != "targets" && operation != "command") {
    ReplyLater(answer, std::nullopt, kUnsupported);
    return handle;
  }

  const LaneKey key = KeyFor(engine, invocation);
  // The epoch fence holds whether or not a lane exists (X3 r1 I1): an
  // earlier epoch, or a cancelled one, is refused once a later one was
  // admitted, even through a lane-free `targets`.
  switch (AdmitEpoch(ExecutionOf(key), key.execution_epoch)) {
    case Admission::kAdmitted:
      break;
    case Admission::kStale:
      ReplyLater(answer, std::nullopt, kStaleExecution);
      return handle;
    case Admission::kFull:
      ReplyLater(answer, std::nullopt, kCapacity);
      return handle;
  }
  // One lane per execution epoch: a later epoch ends the earlier one's lane
  // (epoch advance).
  std::vector<std::string> superseded;
  for (const auto& [lane_key, lane] : lanes_) {
    if (SameExecution(lane_key, key) && lane_key != key) {
      superseded.push_back(lane->id);
    }
  }
  for (std::string& lane_id : superseded) {
    TearDown(std::move(lane_id), kLaneClosed);
  }

  Lane* lane = FindLane(key);
  if (!lane) {
    if (operation == "targets") {
      // No lane yet, so no targets; listing creates none.
      ReplyLater(answer, base::Value(base::ListValue()), {});
      return handle;
    }
    if (lanes_.size() >= kMaxLanes) {
      ReplyLater(answer, std::nullopt, kCapacity);
      return handle;
    }
    lane = CreateLane(key);
    if (!lane) {
      ReplyLater(answer, std::nullopt, kUnavailable);
      return handle;
    }
  }
  std::string payload_json = base::WriteJson(invocation.payload).value_or("");
  if (std::optional<base::Value> replay = lane->replays.Find(
          invocation.idempotency_key, operation, payload_json)) {
    // A replay gets the prior outcome without repeating the action.
    ExtendLane(*lane, invocation.grant_expires_at_ms);
    ReplyLater(answer, std::move(replay), {});
    return handle;
  }
  // A retired call whose attach is still out counts too (X3 r2 I2): it holds
  // an attach on the scoped connection until its cleanup resolves.
  if (lane->queue.size() + lane->running.size() + lane->cleanups.size() >=
          kMaxCallsPerLane ||
      !lane->rate.Admit(base::TimeTicks::Now())) {
    ReplyLater(answer, std::nullopt, kCapacity);
    return handle;
  }
  ExtendLane(*lane, invocation.grant_expires_at_ms);
  auto pending = std::make_unique<Operation>();
  pending->id = operation_id;
  pending->operation = operation;
  pending->payload = invocation.payload.Clone();
  pending->payload_json = std::move(payload_json);
  pending->serial = SerialKey(operation, invocation.payload);
  // On the browser's clock, as every deadline check here reads it. The
  // offset is measured at the session's receipt, so it can carry that
  // frame's latency: it may only shorten a call, never extend it past the
  // grant's own deadline (X3 r4 I1).
  pending->deadline_ms =
      std::min(invocation.deadline_ms,
               invocation.deadline_ms - server_clock_offset_ms_);
  pending->idempotency_key = invocation.idempotency_key;
  pending->handle = answer;
  Enqueue(*lane, std::move(pending));
  return handle;
}

// static
EdgeBrowserControl::ExecutionKey EdgeBrowserControl::ExecutionOf(
    const LaneKey& key) {
  return ExecutionKey{key.engine, key.workspace, key.device, key.execution_id};
}

void EdgeBrowserControl::TouchEpoch(EpochMark& mark) {
  mark.touched = ++epoch_touches_;
}

bool EdgeBrowserControl::HasLiveLane(const ExecutionKey& execution) const {
  return std::ranges::any_of(lanes_, [&execution](const auto& entry) {
    return ExecutionOf(entry.first) == execution;
  });
}

EdgeBrowserControl::EpochMark* EdgeBrowserControl::MarkFor(
    const ExecutionKey& execution) {
  if (auto it = epochs_.find(execution); it != epochs_.end()) {
    return &it->second;
  }
  if (epochs_.size() >= kMaxExecutions) {
    // Forget the least recently touched execution that has no live lane; a
    // live lane's fence is never dropped (X3 r2 I1).
    auto oldest = epochs_.end();
    for (auto it = epochs_.begin(); it != epochs_.end(); ++it) {
      if (!HasLiveLane(it->first) &&
          (oldest == epochs_.end() ||
           it->second.touched < oldest->second.touched)) {
        oldest = it;
      }
    }
    if (oldest == epochs_.end()) {
      return nullptr;
    }
    epochs_.erase(oldest);
  }
  EpochMark mark;
  // A live lane's epoch is a floor even without a mark.
  for (const auto& [lane_key, lane] : lanes_) {
    if (ExecutionOf(lane_key) == execution) {
      mark.epoch = std::max(mark.epoch, lane_key.execution_epoch);
    }
  }
  return &epochs_.emplace(execution, mark).first->second;
}

EdgeBrowserControl::Admission EdgeBrowserControl::AdmitEpoch(
    const ExecutionKey& execution,
    uint64_t epoch) {
  EpochMark* mark = MarkFor(execution);
  if (!mark) {
    return Admission::kFull;
  }
  if (epoch < mark->epoch || (epoch == mark->epoch && mark->cancelled)) {
    return Admission::kStale;
  }
  if (epoch > mark->epoch) {
    mark->epoch = epoch;
    mark->cancelled = false;
  }
  TouchEpoch(*mark);
  return Admission::kAdmitted;
}

bool EdgeBrowserControl::EpochCurrent(const LaneKey& key) const {
  auto it = epochs_.find(ExecutionOf(key));
  // An evicted mark: the lane still exists, so nothing superseded it.
  return it == epochs_.end() || (it->second.epoch == key.execution_epoch &&
                                 !it->second.cancelled);
}

void EdgeBrowserControl::CancelExecution(std::string_view engine,
                                         std::string_view workspace,
                                         std::string_view device,
                                         std::string_view execution_id,
                                         uint64_t epoch) {
  const ExecutionKey execution{std::string(engine), std::string(workspace),
                               std::string(device), std::string(execution_id)};
  // Without room for a mark, no lane of this execution exists (a live lane
  // pins its mark), and a new one could not be admitted either.
  if (EpochMark* mark = MarkFor(execution)) {
    if (epoch >= mark->epoch) {
      mark->epoch = epoch;
      mark->cancelled = true;
    }
    TouchEpoch(*mark);
  }
  std::vector<std::string> ended;
  for (const auto& [lane_key, lane] : lanes_) {
    if (ExecutionOf(lane_key) == execution &&
        lane_key.execution_epoch <= epoch) {
      ended.push_back(lane->id);
    }
  }
  for (std::string& lane_id : ended) {
    TearDown(std::move(lane_id), kLaneClosed);
  }
}

void EdgeBrowserControl::TearDownAll() {
  std::vector<std::string> lane_ids;
  for (const auto& [key, lane] : lanes_) {
    lane_ids.push_back(lane->id);
  }
  for (std::string& lane_id : lane_ids) {
    TearDown(std::move(lane_id), kLaneClosed);
  }
}

EdgeBrowserControl::Lane* EdgeBrowserControl::CreateLane(const LaneKey& key) {
  if (!control_ || !control_ready_) {
    return nullptr;
  }
  auto lane = std::make_unique<Lane>();
  lane->key = key;
  lane->id = base::StrCat({automation::kEdgeLanePrefix,
                           base::Uuid::GenerateRandomV4().AsLowercaseString()});
  base::DictValue params;
  params.Set("lane", lane->id);
  params.Set("label", kLaneLabel);
  if (!control_->Call("Magican.grantLane", std::move(params), nullptr,
                      base::BindOnce(&EdgeBrowserControl::OnLaneGranted,
                                     weak_factory_.GetWeakPtr(), lane->id))) {
    return nullptr;
  }
  Lane* created = lane.get();
  lanes_.emplace(key, std::move(lane));
  return created;
}

void EdgeBrowserControl::OnLaneGranted(std::string lane_id,
                                       std::optional<base::DictValue> reply) {
  // A lane torn down meanwhile was closed and revoked on the control
  // endpoint after this grant, in order. No reply: the control endpoint
  // closed, and OnControlClosed ends every lane.
  Lane* lane = FindLaneById(lane_id);
  if (!lane || !reply) {
    return;
  }
  const std::string* token = reply->FindStringByDottedPath("result.token");
  std::unique_ptr<automation::PrivateEndpoint> endpoint =
      token ? environment_->OpenEndpoint(automation::InternalRole::kEdgeWorker)
            : nullptr;
  if (!endpoint) {
    TearDown(std::move(lane_id), kUnavailable);
    return;
  }
  lane->worker = std::make_unique<EdgeRpcChannel>(
      std::move(endpoint), base::BindOnce(&EdgeBrowserControl::OnWorkerClosed,
                                          weak_factory_.GetWeakPtr(), lane_id));
  lane->worker->Start();
  // The token goes to the scoped endpoint only, and is not kept.
  base::DictValue hello;
  hello.Set("protocol", 0);
  hello.Set("client", "agent-browser");
  hello.Set("lane", lane_id);
  hello.Set("token", *token);
  lane->worker->Call(automation::kHelloMethod, std::move(hello), nullptr,
                     base::BindOnce(&EdgeBrowserControl::OnWorkerHello,
                                    weak_factory_.GetWeakPtr(), lane_id));
}

void EdgeBrowserControl::OnWorkerHello(std::string lane_id,
                                       std::optional<base::DictValue> reply) {
  Lane* lane = FindLaneById(lane_id);
  // No reply: the endpoint closed, and OnWorkerClosed ends the lane.
  if (!lane || !reply) {
    return;
  }
  if (!reply->FindDict("result")) {
    TearDown(std::move(lane_id), kUnavailable);
    return;
  }
  lane->ready = true;
  PumpSoon(lane_id);
}

void EdgeBrowserControl::OnWorkerClosed(std::string lane_id) {
  // Revoked, cut by a control closeLane, or the server went away.
  TearDown(std::move(lane_id), kLaneClosed);
}

void EdgeBrowserControl::ExtendLane(Lane& lane, int64_t grant_expires_at_ms) {
  // The lane outlives its newest grant by one Edge session lease, so the
  // next call of the same execution and epoch finds its tabs. Without a new
  // grant in that time it ends.
  // The grant's expiry is the server's time; read on this clock.
  const int64_t until = grant_expires_at_ms - server_clock_offset_ms_ +
                        lease_.InMilliseconds();
  if (until <= lane.expires_at_ms) {
    return;
  }
  lane.expires_at_ms = until;
  lane.expiry.Start(
      FROM_HERE, base::Milliseconds(std::max<int64_t>(0, until - UnixMillis())),
      base::BindOnce(&EdgeBrowserControl::OnLaneExpired,
                     weak_factory_.GetWeakPtr(), lane.id));
}

void EdgeBrowserControl::OnLaneExpired(std::string lane_id) {
  Lane* lane = FindLaneById(lane_id);
  if (!lane) {
    return;
  }
  const int64_t now = UnixMillis();
  if (now < lane->expires_at_ms) {
    // The wall clock moved back; wait out the rest.
    lane->expiry.Start(FROM_HERE,
                       base::Milliseconds(lane->expires_at_ms - now),
                       base::BindOnce(&EdgeBrowserControl::OnLaneExpired,
                                      weak_factory_.GetWeakPtr(), lane_id));
    return;
  }
  TearDown(std::move(lane_id), kLaneClosed);
}

void EdgeBrowserControl::TearDown(std::string lane_id,
                                  std::string_view error_code) {
  auto it = std::ranges::find_if(lanes_, [&lane_id](const auto& entry) {
    return entry.second->id == lane_id;
  });
  if (it == lanes_.end()) {
    return;
  }
  std::unique_ptr<Lane> lane = std::move(it->second);
  lanes_.erase(it);
  // Calls still waiting are answered, never with the lane's late replies.
  for (const auto& [id, running] : lane->running) {
    operation_lanes_.erase(id);
    ReplyLater(running->handle, std::nullopt, error_code);
  }
  for (const std::unique_ptr<Operation>& waiting : lane->queue) {
    operation_lanes_.erase(waiting->id);
    ReplyLater(waiting->handle, std::nullopt, error_code);
  }
  // The scoped endpoint closes; its connection drops what it still owed.
  lane->worker.reset();
  if (control_ && control_ready_) {
    // Tabs the lane opened close through the lane cleanup contract (contract
    // v1 §4.4), then the token goes. In order on the control endpoint, after
    // the grant if that is still outstanding.
    base::DictValue close;
    close.Set("lane", lane_id);
    close.Set("keepTabs", false);
    control_->Call("Magican.closeLane", std::move(close), nullptr,
                   base::DoNothing());
    base::DictValue revoke;
    revoke.Set("lane", lane_id);
    control_->Call("Magican.revokeLane", std::move(revoke), nullptr,
                   base::DoNothing());
  }
}

void EdgeBrowserControl::Enqueue(Lane& lane,
                                 std::unique_ptr<Operation> operation) {
  operation_lanes_[operation->id] = lane.id;
  lane.queue.push_back(std::move(operation));
  PumpSoon(lane.id);
}

void EdgeBrowserControl::PumpSoon(const std::string& lane_id) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&EdgeBrowserControl::Pump,
                                weak_factory_.GetWeakPtr(), lane_id));
}

void EdgeBrowserControl::Pump(std::string lane_id) {
  // One operation at a time per serial key, in arrival order for each key;
  // different keys run in parallel (C1, 2 Dec 19:50).
  Lane* lane = FindLaneById(lane_id);
  if (!lane || !lane->ready) {
    return;
  }
  std::vector<uint64_t> started;
  std::set<std::string> held = lane->busy;
  for (auto it = lane->queue.begin(); it != lane->queue.end();) {
    if (!held.insert((*it)->serial).second) {
      ++it;
      continue;
    }
    const uint64_t id = (*it)->id;
    lane->busy.insert((*it)->serial);
    lane->running.emplace(id, std::move(*it));
    it = lane->queue.erase(it);
    started.push_back(id);
  }
  for (const uint64_t id : started) {
    // Execute may finish an earlier one, or end the lane, synchronously:
    // look both up again.
    lane = FindLaneById(lane_id);
    if (!lane) {
      return;
    }
    Operation* operation = Running(*lane, id);
    if (!operation) {
      continue;
    }
    if (operation->deadline_ms <= UnixMillis()) {
      // Its deadline passed while it waited: it never starts.
      Finish(lane_id, id, std::nullopt, kDeadlineExceeded);
      continue;
    }
    operation->deadline.Start(
        FROM_HERE,
        base::Milliseconds(
            std::max<int64_t>(0, operation->deadline_ms - UnixMillis())),
        base::BindOnce(&EdgeBrowserControl::OnOperationDeadline,
                       weak_factory_.GetWeakPtr(), lane_id, id));
    Execute(*lane, *operation);
  }
}

EdgeBrowserControl::Operation* EdgeBrowserControl::Running(Lane& lane,
                                                           uint64_t operation) {
  auto it = lane.running.find(operation);
  return it == lane.running.end() ? nullptr : it->second.get();
}

void EdgeBrowserControl::Execute(Lane& lane, Operation& operation) {
  const std::string lane_id = lane.id;
  const uint64_t id = operation.id;
  if (operation.operation == "targets") {
    SendOnWorker(lane, operation, "Target.getTargets", base::DictValue(),
                 nullptr,
                 base::BindOnce(&EdgeBrowserControl::OnTargets,
                                weak_factory_.GetWeakPtr(), lane_id, id),
                 /*forgettable=*/true);
    return;
  }
  base::expected<TunnelCommand, std::string_view> command =
      ParseTunnelCommand(operation.payload);
  if (!command.has_value()) {
    Finish(lane_id, id, std::nullopt, command.error());
    return;
  }
  // Handles in, real IDs out to the session, in the protocol's routing
  // fields only. A handle of another lane, or a real ID the remote never
  // had, names nothing this lane owns.
  operation.method = command->method;
  operation.page = command->page;
  if (!TranslateParams(command->method, !command->page, command->params,
                       lane.handles)) {
    Finish(lane_id, id, UnknownTargetReply(), {});
    return;
  }
  if (!command->page) {
    // A browser-level call naming a target (now its real ID) keeps that
    // target's alias for its reply.
    if (const std::string* target = command->params.FindString("targetId");
        target && lane.handles.KnownHandleFor(*target)) {
      operation.pinned = *target;
      lane.handles.Pin(operation.pinned);
    }
    const int rpc = SendOnWorker(
        lane, operation, command->method, std::move(command->params), nullptr,
        base::BindOnce(&EdgeBrowserControl::OnBrowserCommand,
                       weak_factory_.GetWeakPtr(), lane_id, id),
        /*forgettable=*/false);
    if (command->method == "Target.attachToTarget") {
      // Its session is detached when the reply comes; the target is held
      // until then.
      operation.attach_rpc = rpc;
    }
    return;
  }
  std::optional<std::string> target = lane.handles.RealFor(command->target);
  if (!target) {
    Finish(lane_id, id, UnknownTargetReply(), {});
    return;
  }
  operation.pinned = *target;
  lane.handles.Pin(operation.pinned);
  operation.params = std::move(command->params);
  base::DictValue attach;
  attach.Set("targetId", *target);
  attach.Set("flatten", true);
  operation.attach_rpc = SendOnWorker(
      lane, operation, "Target.attachToTarget", std::move(attach), nullptr,
      base::BindOnce(&EdgeBrowserControl::OnAttached,
                     weak_factory_.GetWeakPtr(), lane_id, id),
      /*forgettable=*/false);
}

int EdgeBrowserControl::SendOnWorker(Lane& lane,
                                     Operation& operation,
                                     std::string_view method,
                                     base::DictValue params,
                                     const std::string* session_id,
                                     RpcReply reply,
                                     bool forgettable) {
  // A send that fails closes the endpoint; OnWorkerClosed then ends the lane
  // and answers the call.
  const int rpc = lane.worker ? lane.worker->Call(method, std::move(params),
                                                  session_id, std::move(reply))
                              : 0;
  if (rpc && forgettable) {
    operation.pending_rpcs.push_back(rpc);
  }
  return rpc;
}

void EdgeBrowserControl::OnTargets(std::string lane_id,
                                   uint64_t operation,
                                   std::optional<base::DictValue> reply) {
  Lane* lane = FindLaneById(lane_id);
  if (!reply || !lane || !Running(*lane, operation)) {
    return;
  }
  std::optional<base::Value> targets = ShapeTargets(*reply, lane->handles);
  const std::string_view error = targets ? std::string_view() : kUnavailable;
  Finish(lane_id, operation, std::move(targets), error);
}

void EdgeBrowserControl::OnBrowserCommand(
    std::string lane_id,
    uint64_t operation,
    std::optional<base::DictValue> reply) {
  Lane* lane = FindLaneById(lane_id);
  if (!reply || !lane) {
    return;
  }
  // Target.attachToTarget at the browser level: the session ends with the
  // command, as it did when the legacy per-command connection closed. Done
  // even when the call already ended, so no attachment is left behind.
  const std::string* session =
      reply->FindStringByDottedPath("result.sessionId");
  if (ResolveCleanup(*lane, operation, session)) {
    return;
  }
  if (session) {
    DetachSession(*lane, *session);
  }
  Operation* running = Running(*lane, operation);
  if (!running) {
    return;
  }
  running->attach_rpc = 0;
  const std::string method = running->method;
  Finish(lane_id, operation,
         ShapeCommandReply(method, /*browser_level=*/true, std::move(*reply),
                           lane->handles),
         {});
}

void EdgeBrowserControl::OnAttached(std::string lane_id,
                                    uint64_t operation,
                                    std::optional<base::DictValue> reply) {
  Lane* lane = FindLaneById(lane_id);
  if (!reply || !lane) {
    return;
  }
  const std::string* session =
      reply->FindStringByDottedPath("result.sessionId");
  // The call ended while the attach was on its way: its session is detached
  // before its target is free again.
  if (ResolveCleanup(*lane, operation, session)) {
    return;
  }
  Operation* running = Running(*lane, operation);
  if (!running) {
    if (session) {
      DetachSession(*lane, *session);
    }
    return;
  }
  running->attach_rpc = 0;
  if (!session) {
    // The attach's own refusal, as a local lane would see it (not owned,
    // run ended, under user control, gone).
    const std::string method = running->method;
    Finish(lane_id, operation,
           ShapeCommandReply(method, /*browser_level=*/false,
                             std::move(*reply), lane->handles),
           {});
    return;
  }
  running->session = *session;
  // Re-checked here, not only when the attach went out (X3 r1 I3): a reply
  // handled after the call's deadline, or after its epoch was superseded or
  // cancelled, sends nothing. Finish detaches the session.
  if (running->deadline_ms <= UnixMillis()) {
    Finish(lane_id, operation, std::nullopt, kDeadlineExceeded);
    return;
  }
  if (!EpochCurrent(lane->key)) {
    Finish(lane_id, operation, std::nullopt, kStaleExecution);
    return;
  }
  SendOnWorker(*lane, *running, running->method, std::move(running->params),
               &*running->session,
               base::BindOnce(&EdgeBrowserControl::OnPageCommand,
                              weak_factory_.GetWeakPtr(), lane_id, operation),
               /*forgettable=*/true);
}

void EdgeBrowserControl::OnPageCommand(std::string lane_id,
                                       uint64_t operation,
                                       std::optional<base::DictValue> reply) {
  Lane* lane = FindLaneById(lane_id);
  if (!reply || !lane || !Running(*lane, operation)) {
    return;
  }
  // Finish detaches the command's session.
  const std::string method = Running(*lane, operation)->method;
  Finish(lane_id, operation,
         ShapeCommandReply(method, /*browser_level=*/false, std::move(*reply),
                           lane->handles),
         {});
}

void EdgeBrowserControl::DetachSession(Lane& lane,
                                       const std::string& session_id) {
  if (!lane.worker) {
    return;
  }
  base::DictValue params;
  params.Set("sessionId", session_id);
  lane.worker->Call("Target.detachFromTarget", std::move(params), nullptr,
                    base::DoNothing());
}

void EdgeBrowserControl::Retire(Lane& lane,
                                std::unique_ptr<Operation> operation) {
  if (lane.worker) {
    for (int rpc : operation->pending_rpcs) {
      lane.worker->Forget(rpc);
    }
  }
  if (operation->session) {
    DetachSession(lane, *operation->session);
  }
  // Its reply, if any, is shaped by now.
  if (!operation->pinned.empty()) {
    lane.handles.Unpin(operation->pinned);
  }
  if (operation->attach_rpc) {
    // Its attach may still create a session on the target: hold the target
    // until that session is detached (X3 r1 I2).
    auto cleanup = std::make_unique<Cleanup>();
    cleanup->serial = operation->serial;
    cleanup->timer.Start(
        FROM_HERE, kAttachCleanupTimeout,
        base::BindOnce(&EdgeBrowserControl::OnCleanupTimeout,
                       weak_factory_.GetWeakPtr(), lane.id, operation->id));
    lane.cleanups[operation->id] = std::move(cleanup);
  } else {
    lane.busy.erase(operation->serial);
  }
  PumpSoon(lane.id);
}

bool EdgeBrowserControl::ResolveCleanup(Lane& lane,
                                        uint64_t operation,
                                        const std::string* session) {
  auto it = lane.cleanups.find(operation);
  if (it == lane.cleanups.end()) {
    return false;
  }
  // The detach goes out before the target is free, so the next call's
  // attach follows it on the scoped connection.
  if (session) {
    DetachSession(lane, *session);
  }
  lane.busy.erase(it->second->serial);
  lane.cleanups.erase(it);
  PumpSoon(lane.id);
  return true;
}

void EdgeBrowserControl::OnCleanupTimeout(std::string lane_id,
                                          uint64_t operation) {
  Lane* lane = FindLaneById(lane_id);
  if (!lane || !lane->cleanups.contains(operation)) {
    return;
  }
  // The scoped connection never answered the attach: its session cannot be
  // named, so the lane ends, which closes every session it has.
  TearDown(std::move(lane_id), kLaneClosed);
}

// static
void EdgeBrowserControl::OnVersion(base::WeakPtr<CallHandle> answer,
                                   std::optional<base::DictValue> reply) {
  std::optional<base::Value> version =
      reply ? ShapeVersion(*reply) : std::nullopt;
  const std::string_view error = version ? std::string_view() : kUnavailable;
  ReplyLater(std::move(answer), std::move(version), error);
}

void EdgeBrowserControl::OnOperationDeadline(std::string lane_id,
                                             uint64_t operation) {
  Finish(lane_id, operation, std::nullopt, kDeadlineExceeded);
}

void EdgeBrowserControl::Finish(const std::string& lane_id,
                                uint64_t operation,
                                std::optional<base::Value> payload,
                                std::string_view error_code) {
  Lane* lane = FindLaneById(lane_id);
  if (!lane) {
    return;
  }
  auto it = lane->running.find(operation);
  if (it == lane->running.end()) {
    return;
  }
  std::unique_ptr<Operation> finished = std::move(it->second);
  lane->running.erase(it);
  operation_lanes_.erase(operation);
  if (payload && error_code.empty()) {
    lane->replays.Store(finished->idempotency_key, finished->operation,
                        finished->payload_json, *payload);
  }
  ReplyLater(finished->handle, std::move(payload), error_code);
  Retire(*lane, std::move(finished));
}

void EdgeBrowserControl::DropOperation(uint64_t operation) {
  auto entry = operation_lanes_.find(operation);
  if (entry == operation_lanes_.end()) {
    return;
  }
  const std::string lane_id = entry->second;
  operation_lanes_.erase(entry);
  Lane* lane = FindLaneById(lane_id);
  if (!lane) {
    return;
  }
  if (auto it = lane->running.find(operation); it != lane->running.end()) {
    // The call was cancelled or erased: it fails alone, its late reply is
    // dropped and its session detached. The lane stays (C1 19:50).
    std::unique_ptr<Operation> dropped = std::move(it->second);
    lane->running.erase(it);
    Retire(*lane, std::move(dropped));
    return;
  }
  std::erase_if(lane->queue, [operation](const auto& waiting) {
    return waiting->id == operation;
  });
}

// static
void EdgeBrowserControl::ReplyLater(base::WeakPtr<CallHandle> handle,
                                    std::optional<base::Value> payload,
                                    std::string_view error_code) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&CallHandle::Complete, std::move(handle),
                     std::move(payload), std::string(error_code)));
}

std::unique_ptr<EdgeBrowserControl::Environment>
CreateBrowserControlEnvironment(Profile& profile) {
  return std::make_unique<AutomationEnvironment>(profile);
}

}  // namespace magican::edge
