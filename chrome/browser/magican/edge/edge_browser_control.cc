// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_browser_control.h"

#include <algorithm>
#include <deque>
#include <limits>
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
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/automation/method_policy.h"
#include "chrome/browser/profiles/profile.h"

namespace magican::edge {

namespace {

// While automation is not serving yet (or stopped), the control endpoint is
// tried again this often.
constexpr auto kControlRetry = base::Seconds(10);
// Shown as the lane's task group title ("✱ Remote", contract v1 §4.1).
constexpr char kLaneLabel[] = "Remote";

int64_t UnixMillis() {
  return base::Time::Now().InMillisecondsSinceUnixEpoch();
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
// browser keeps no buffer of them. When the endpoint closes, replies still
// owed are dropped and `closed` runs; its owner fails what waited on them.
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
    pending_.clear();
    if (closed_callback_) {
      // May destroy `this`.
      std::move(closed_callback_).Run();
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
  int64_t deadline_ms = 0;
  std::string idempotency_key;
  base::WeakPtr<CallHandle> handle;
  // While running: the deadline, and the commands awaiting a reply.
  base::OneShotTimer deadline;
  std::vector<int> pending_rpcs;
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
  std::unique_ptr<Operation> running;
  // Unix ms. The lane ends then unless a newer grant extends it.
  int64_t expires_at_ms = 0;
  base::OneShotTimer expiry;
};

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

void EdgeBrowserControl::Activate(base::TimeDelta lease) {
  active_ = true;
  lease_ = lease;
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
  if (!reply || !reply->FindDict("result")) {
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
  // The server's side revoked every lane this endpoint granted when it went
  // away (AutomationSession's destructor): only local state is left.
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
  if (operation != "targets" && operation != "command") {
    ReplyLater(answer, std::nullopt, kUnsupported);
    return handle;
  }

  const LaneKey key = KeyFor(engine, invocation);
  // One lane per execution epoch: a later epoch ends the earlier one's lane
  // (epoch advance), and an earlier epoch is refused once a later one ran.
  std::vector<std::string> superseded;
  for (const auto& [lane_key, lane] : lanes_) {
    if (!SameExecution(lane_key, key)) {
      continue;
    }
    if (lane_key.execution_epoch > key.execution_epoch) {
      ReplyLater(answer, std::nullopt, kStaleExecution);
      return handle;
    }
    if (lane_key != key) {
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
  if (lane->queue.size() + (lane->running ? 1u : 0u) >= kMaxCallsPerLane) {
    ReplyLater(answer, std::nullopt, kCapacity);
    return handle;
  }
  ExtendLane(*lane, invocation.grant_expires_at_ms);
  auto pending = std::make_unique<Operation>();
  pending->id = operation_id;
  pending->operation = operation;
  pending->payload = invocation.payload.Clone();
  pending->deadline_ms = invocation.deadline_ms;
  pending->idempotency_key = invocation.idempotency_key;
  pending->handle = answer;
  Enqueue(*lane, std::move(pending));
  return handle;
}

void EdgeBrowserControl::OnCancelled(std::string_view engine,
                                     const Invocation& invocation) {
  if (Lane* lane = FindLane(KeyFor(engine, invocation))) {
    TearDown(lane->id, kLaneClosed);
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
  // endpoint after this grant, in order.
  Lane* lane = FindLaneById(lane_id);
  if (!lane) {
    return;
  }
  const std::string* token =
      reply ? reply->FindStringByDottedPath("result.token") : nullptr;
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
  if (!lane) {
    return;
  }
  if (!reply || !reply->FindDict("result")) {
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
  const int64_t until = grant_expires_at_ms + lease_.InMilliseconds();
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
  if (lane->running) {
    operation_lanes_.erase(lane->running->id);
    ReplyLater(lane->running->handle, std::nullopt, error_code);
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
  // One operation at a time per lane: mutations are serialized.
  Lane* lane = FindLaneById(lane_id);
  if (!lane || !lane->ready || lane->running || lane->queue.empty()) {
    return;
  }
  lane->running = std::move(lane->queue.front());
  lane->queue.pop_front();
  Operation& operation = *lane->running;
  operation.deadline.Start(
      FROM_HERE,
      base::Milliseconds(
          std::max<int64_t>(0, operation.deadline_ms - UnixMillis())),
      base::BindOnce(&EdgeBrowserControl::OnOperationDeadline,
                     weak_factory_.GetWeakPtr(), lane_id, operation.id));
  Execute(*lane, operation);
}

void EdgeBrowserControl::Execute(Lane& lane, Operation& operation) {
  // The tunnel comes with the next slice.
  Finish(lane.id, operation.id, std::nullopt, kUnsupported);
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
  if (!lane || !lane->running || lane->running->id != operation) {
    return;
  }
  std::unique_ptr<Operation> finished = std::move(lane->running);
  operation_lanes_.erase(operation);
  if (lane->worker) {
    for (int rpc : finished->pending_rpcs) {
      lane->worker->Forget(rpc);
    }
  }
  ReplyLater(finished->handle, std::move(payload), error_code);
  PumpSoon(lane_id);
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
  if (lane->running && lane->running->id == operation) {
    if (lane->worker) {
      for (int rpc : lane->running->pending_rpcs) {
        lane->worker->Forget(rpc);
      }
    }
    lane->running.reset();
    PumpSoon(lane_id);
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
