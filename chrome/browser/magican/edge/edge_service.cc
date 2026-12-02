// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_service.h"

#include <algorithm>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/logging.h"
#include "base/strings/strcat.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/uuid.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "components/version_info/version_info.h"
#include "content/public/browser/storage_partition.h"
#include "net/http/http_util.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "url/origin.h"
#include "url/url_constants.h"

namespace magican::edge {
namespace {

constexpr size_t kMaxProfileBytes = 32 * 1024;
constexpr auto kHandshakeTimeout = base::Seconds(20);
constexpr auto kOwnershipRetryDelay = base::Seconds(10);
constexpr auto kMaxBackoff = base::Seconds(60);

constexpr net::NetworkTrafficAnnotationTag kEdgeTraffic =
    net::DefineNetworkTrafficAnnotation("magican_edge_bridge", R"(
      semantics {
        sender: "Magican Edge"
        description: "The outbound, enrolled-device control channel."
        trigger: "A user enrolled an Edge device with the selected server."
        data: "A paired-device credential, capability status and scoped local operation results."
        destination: OTHER
        destination_other: "The remote Magician server selected by the user."
      }
      policy {
        cookies_allowed: NO
        setting: "Enabled by enrollment and operator-owned cutover."
        policy_exception_justification: "User-managed private server."
      })");

bool ValidHeaderValue(const std::string* value, size_t max_length) {
  return value && !value->empty() && value->size() <= max_length &&
         net::HttpUtil::IsValidHeaderValue(*value);
}

int64_t UnixMillis() {
  return base::Time::Now().InMillisecondsSinceUnixEpoch();
}

}  // namespace

EdgeService::EdgeService(
    EdgeCredentialReader& credentials,
    network::NetworkContextGetter context,
    scoped_refptr<network::SharedURLLoaderFactory> host_factory,
    PrefService* prefs,
    std::unique_ptr<EdgeBrowserControl::Environment> browser_environment)
    : credentials_(credentials),
      context_(std::move(context)),
      host_factory_(std::move(host_factory)),
      prefs_(prefs) {
  if (browser_environment) {
    browser_control_ = std::make_unique<EdgeBrowserControl>(
        std::move(browser_environment),
        base::BindRepeating(&EdgeService::SyncBrowserControl,
                            weak_factory_.GetWeakPtr()));
  }
}

EdgeService::~EdgeService() = default;

void EdgeService::Configure(std::optional<EdgeConfiguration> configuration) {
  if (configuration && (!configuration->engine_session_active ||
                        !IsRemoteEdgeOrigin(configuration->origin) ||
                        !configuration->runtime_root.IsAbsolute())) {
    configuration.reset();
  }
  const bool same_identity =
      configuration && configuration_ &&
      configuration->origin == configuration_->origin &&
      configuration->runtime_root == configuration_->runtime_root &&
      configuration->credential_revision == configuration_->credential_revision;
  if (same_identity &&
      (ownership_ || ownership_pending_ || ownership_retry_.IsRunning())) {
    const bool changed =
        configuration_->cua_operations != configuration->cua_operations ||
        configuration_->messages_available != configuration->messages_available;
    configuration_ = std::move(configuration);
    if (changed && profile_) {
      UpdateCapabilities();
    }
    return;
  }

  ++settings_revision_;
  pending_enrollment_.reset();
  enrollment_exchange_.reset();
  revocation_request_.reset();
  enrollment_to_save_.reset();
  credential_operation_pending_ = false;
  status_message_ = {};
  ownership_retry_.Stop();
  reconnect_.Stop();
  ResetConnection();
  ownership_.reset();
  profile_.reset();
  configuration_ = std::move(configuration);
  backoff_ = base::Seconds(2);
  AcquireOwnership();
}

void EdgeService::AcquireOwnership() {
  if (!configuration_ || ownership_ || ownership_pending_) {
    return;
  }
  ownership_pending_ = true;
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock()},
      base::BindOnce(&AcquireEdgeOwnership, configuration_->runtime_root),
      base::BindOnce(&EdgeService::OnOwnership, weak_factory_.GetWeakPtr(),
                     settings_revision_));
}

std::optional<EdgeService::Profile> EdgeService::ReadProfile(
    const GURL& origin,
    std::optional<std::string> encoded) {
  if (!encoded || encoded->size() > kMaxProfileBytes) {
    return std::nullopt;
  }
  auto fields = base::JSONReader::ReadDict(*encoded, base::JSON_PARSE_RFC);
  if (!fields || fields->FindInt("schema_version") != 1) {
    return std::nullopt;
  }
  const std::string* stored_origin = fields->FindString("origin");
  const std::string* device = fields->FindString("device_id");
  const std::string* workspace = fields->FindString("workspace");
  const std::string* bearer = fields->FindString("token");
  const std::string* principal = fields->FindString("principal");
  const std::string* label = fields->FindString("label");
  if (!stored_origin ||
      *stored_origin != url::Origin::Create(origin).Serialize() ||
      !ValidHeaderValue(device, 160) || !workspace || workspace->empty() ||
      workspace->size() > 160 || !ValidHeaderValue(bearer, 4096) ||
      !principal || principal->empty() || !label || label->empty()) {
    return std::nullopt;
  }
  Profile profile{*device, *workspace, *bearer, {}, {}};
  if (const auto* outer = fields->Find("cloudflare_access");
      outer && !outer->is_none()) {
    const auto* access = outer->GetIfDict();
    if (!access) {
      return std::nullopt;
    }
    const std::string* id = access->FindString("client_id");
    const std::string* secret = access->FindString("client_secret");
    if (!ValidHeaderValue(id, 4096) || !ValidHeaderValue(secret, 4096)) {
      return std::nullopt;
    }
    profile.access_id = *id;
    profile.access_secret = *secret;
  }
  return profile;
}

void EdgeService::OnOwnership(uint64_t revision, EdgeOwnershipAttempt attempt) {
  ownership_pending_ = false;
  if (!configuration_ || revision != settings_revision_) {
    attempt.lease.reset();
    AcquireOwnership();
    return;
  }
  if (!attempt.lease.is_valid()) {
    // A previous credential operation can still be holding our old lease.
    // Retry only while the marker selects the browser. Acquisition checks
    // the marker again before any credential read.
    if (attempt.browser_selected) {
      ownership_retry_.Start(FROM_HERE, kOwnershipRetryDelay, this,
                             &EdgeService::AcquireOwnership);
    }
    return;
  }
  ownership_ = base::MakeRefCounted<OwnershipLease>(std::move(attempt.lease));
  credential_operation_pending_ = true;
  credentials_->ReadAuthorizedEdgeProfile(
      configuration_->origin,
      base::BindOnce(&EdgeService::OnProfile, weak_factory_.GetWeakPtr(),
                     revision));
}

void EdgeService::OnProfile(uint64_t revision,
                            std::optional<std::string> encoded) {
  if (revision != settings_revision_ || !configuration_) {
    return;
  }
  credential_operation_pending_ = false;
  profile_ = ReadProfile(configuration_->origin, std::move(encoded));
  if (!profile_) {
    status_message_ = "Authorize Keychain access or enroll this browser.";
    return;
  }
  status_message_ = {};
  UpdateCapabilities();
  Connect();
}

void EdgeService::Connect() {
  if (!configuration_ || !profile_ || !ownership_ || socket_) {
    return;
  }
  GURL::Replacements replacements;
  replacements.SetSchemeStr(url::kWssScheme);
  replacements.SetPathStr("/api/magician/v2/edge/bridge");
  const GURL url = configuration_->origin.ReplaceComponents(replacements);
  socket_ = std::make_unique<streaming_client::StreamingWebSocketClient>(
      url, context_, kEdgeTraffic,
      static_cast<streaming_client::StreamingWebSocketClient::Delegate*>(this),
      streaming_client::StreamingWebSocketClient::WireFormat::kJson);
  handshake_timeout_.Start(FROM_HERE, kHandshakeTimeout, this,
                           &EdgeService::Disconnect);
  socket_->Connect();
}

void EdgeService::Send(std::string message) {
  if (socket_ && !closing_ && !message.empty()) {
    socket_->Send(std::vector<uint8_t>(message.begin(), message.end()));
  }
}

void EdgeService::OnConnected() {
  Send(EncodeHello(profile_->device_id, profile_->workspace,
                   version_info::GetVersionNumber(),
                   base::Uuid::GenerateRandomV4().AsLowercaseString(),
                   CapabilitiesForAdvertisement()));
}

void EdgeService::OnMessage(std::vector<uint8_t> frame) {
  if (closing_) {
    return;
  }
  if (frame.empty()) {
    Disconnect();
    return;
  }
  std::string_view text(reinterpret_cast<const char*>(frame.data()),
                        frame.size());
  auto message = DecodeServerMessage(text, UnixMillis());
  if (!message ||
      (session_.has_value() == std::holds_alternative<Session>(*message))) {
    Disconnect();
    return;
  }
  if (auto* accepted = std::get_if<Session>(&*message)) {
    session_ = std::move(*accepted);
    handshake_timeout_.Stop();
    backoff_ = base::Seconds(2);
    heartbeat_.Start(
        FROM_HERE, base::Milliseconds(session_->heartbeat_ms),
        base::BindRepeating(
            [](EdgeService* service) {
              service->Send(EncodeHeartbeat(*service->session_, UnixMillis()));
            },
            base::Unretained(this)));
    if (browser_control_) {
      // The private control endpoint opens with the paired session.
      browser_control_->Activate(base::Milliseconds(session_->lease_ms),
                                 session_->server_time_ms - UnixMillis());
    }
  } else if (auto* invoke = std::get_if<Invocation>(&*message)) {
    OnInvoke(std::move(*invoke));
  } else if (const auto* execution =
                 std::get_if<ExecutionCancellation>(&*message)) {
    // Bound to this connection, workspace and device; anything else is a
    // protocol violation.
    if (execution->session_id != session_->id ||
        execution->session_generation != session_->generation ||
        execution->workspace_id != profile_->workspace ||
        execution->device_id != profile_->device_id) {
      Disconnect();
      return;
    }
    if (browser_control_) {
      browser_control_->CancelExecution(
          configuration_->origin.spec(), execution->workspace_id,
          execution->device_id, execution->execution_id,
          execution->execution_epoch);
    }
  } else {
    const auto& cancel = std::get<Cancellation>(*message);
    if (cancel.session_id == session_->id &&
        cancel.session_generation == session_->generation) {
      // A cancelled call fails alone (C1, 2 Dec 19:50): erasing it drops
      // its late reply, and for a browser call detaches its session. The
      // lane stays.
      calls_.erase(cancel.request_id);
    } else {
      Disconnect();
    }
  }
}

bool EdgeService::IsRemoteBrowserControlAllowed() const {
  if (!prefs_ || !configuration_ || !profile_) {
    return false;
  }
  const auto* server = prefs_->GetDict(prefs::kMagicanEdgeBrowserControl)
                           .FindDict(configuration_->origin.spec());
  const auto* workspace =
      server ? server->FindDict(profile_->workspace) : nullptr;
  return !workspace || workspace->FindBool(profile_->device_id).value_or(true);
}

bool EdgeService::SetRemoteBrowserControlAllowed(
    std::string_view expected_workspace,
    std::string_view expected_device,
    bool allowed) {
  if (!prefs_ || !ownership_ || !configuration_ || !profile_ ||
      profile_->workspace != expected_workspace ||
      profile_->device_id != expected_device) {
    return false;
  }
  if (IsRemoteBrowserControlAllowed() == allowed) {
    return true;
  }
  {
    ScopedDictPrefUpdate update(prefs_, prefs::kMagicanEdgeBrowserControl);
    update->EnsureDict(configuration_->origin.spec())
        ->EnsureDict(profile_->workspace)
        ->Set(profile_->device_id, allowed);
  }
  UpdateBrowserControlPolicy();
  return true;
}

void EdgeService::OnInvoke(Invocation invocation) {
  if (invocation.session_id != session_->id ||
      invocation.session_generation != session_->generation ||
      calls_.contains(invocation.request_id)) {
    Disconnect();
    return;
  }
  if (invocation.capability == kBrowserControl &&
      !IsRemoteBrowserControlAllowed()) {
    Send(EncodeResult(invocation, std::nullopt, "host_capability_unavailable"));
    return;
  }
  const auto capability = std::ranges::find(
      capabilities_, invocation.capability, &Capability::name);
  if (capability == capabilities_.end() ||
      !CanDispatch(invocation, *session_, profile_->device_id,
                   profile_->workspace, *capability)) {
    Send(EncodeResult(invocation, std::nullopt, "host_capability_unavailable"));
    return;
  }
  if (std::ranges::any_of(calls_, [&invocation](const auto& entry) {
        return IsSameInFlightOperation(entry.second.invocation, invocation);
      })) {
    Send(EncodeResult(invocation, std::nullopt, "host_operation_in_flight"));
    return;
  }
  if (calls_.size() >= static_cast<size_t>(session_->max_in_flight) ||
      std::ranges::count_if(calls_, [&](const auto& entry) {
        return entry.second.invocation.capability == invocation.capability;
      }) >= capability->max_in_flight) {
    Send(EncodeResult(invocation, std::nullopt, "host_capacity_reached"));
    return;
  }
  std::string request_id = invocation.request_id;
  if (invocation.capability == kBrowserControl) {
    if (!browser_control_) {
      Send(EncodeResult(invocation, std::nullopt,
                        "host_capability_unavailable"));
      return;
    }
    auto& call = calls_
                     .emplace(request_id, Call{std::move(invocation), nullptr,
                                               nullptr})
                     .first->second;
    // Answers later, never inside Start, so the call is in calls_ first.
    call.browser = browser_control_->Start(
        configuration_->origin.spec(), call.invocation,
        base::BindOnce(&EdgeService::OnHostReply, weak_factory_.GetWeakPtr(),
                       std::move(request_id)));
    return;
  }
  auto request = std::make_unique<HostRequest>(
      host_factory_, base::BindOnce(&EdgeService::OnHostReply,
                                    weak_factory_.GetWeakPtr(), request_id));
  auto& call =
      calls_
          .emplace(std::move(request_id),
                   Call{std::move(invocation), std::move(request), nullptr})
          .first->second;
  call.request->Start(configuration_->runtime_root, call.invocation);
}

void EdgeService::OnHostReply(std::string request_id,
                              std::optional<base::Value> payload,
                              std::string error_code) {
  auto it = calls_.find(request_id);
  if (it == calls_.end()) {
    return;
  }
  // A host callback can arrive after its timer deadline. Do not publish its
  // data after the corresponding execution grant has expired.
  const bool late = UnixMillis() >= it->second.invocation.deadline_ms;
  auto message = EncodeResult(it->second.invocation,
                              late ? std::nullopt : std::move(payload),
                              late ? kDeadlineExceeded : error_code);
  calls_.erase(it);
  Send(std::move(message));
}

void EdgeService::UpdateCapabilities() {
  ++capability_generation_;
  capabilities_.clear();
  std::vector<std::string> operations;
  for (const auto& operation : configuration_->cua_operations) {
    if (IsOperationToken(operation) && operation != "." && operation != ".." &&
        std::ranges::find(operations, operation) == operations.end()) {
      operations.push_back(operation);
      if (operations.size() == 64) {
        break;
      }
    }
  }
  if (!operations.empty()) {
    capabilities_.push_back(
        Capability{std::string(kCua), capability_generation_,
                   std::move(operations), 256 * 1024, 8 * 1024 * 1024, 1});
  }
  if (configuration_->messages_available) {
    capabilities_.push_back(Capability{std::string(kMessages),
                                       capability_generation_,
                                       {"query"},
                                       64 * 1024,
                                       2 * 1024 * 1024,
                                       2});
  }
  if (BrowserControlReady()) {
    capabilities_.push_back(
        EdgeBrowserControl::Descriptor(capability_generation_));
  }
  calls_.clear();
  if (browser_control_) {
    // Every lane belongs to the old capability generation.
    browser_control_->TearDownAll();
  }
  PublishCapabilities();
}

void EdgeService::UpdateBrowserControlPolicy() {
  std::erase_if(calls_, [](const auto& entry) {
    return entry.second.invocation.capability == kBrowserControl;
  });
  if (browser_control_) {
    // Turned off, or a new generation: no lane outlives the old grants.
    browser_control_->TearDownAll();
  }
  const auto browser_control =
      std::ranges::find(capabilities_, kBrowserControl, &Capability::name);
  if (browser_control == capabilities_.end()) {
    return;
  }
  // Re-enabling control must not make an old browser grant valid again.
  // Other capability generations and their outstanding calls remain valid.
  browser_control->generation = ++capability_generation_;
  PublishCapabilities();
}

bool EdgeService::BrowserControlReady() const {
  return browser_control_ && session_ &&
         EdgeBrowserControl::RunEndFencePresent() &&
         browser_control_->IsReady();
}

void EdgeService::SyncBrowserControl() {
  const bool ready = BrowserControlReady();
  const auto present =
      std::ranges::find(capabilities_, kBrowserControl, &Capability::name);
  if (ready == (present != capabilities_.end())) {
    return;
  }
  if (ready) {
    // A fresh generation: no grant from an earlier advertisement is valid.
    capabilities_.push_back(
        EdgeBrowserControl::Descriptor(++capability_generation_));
  } else {
    // Withdrawn when a dependency is lost. Calls and lanes go with it.
    capabilities_.erase(present);
    std::erase_if(calls_, [](const auto& entry) {
      return entry.second.invocation.capability == kBrowserControl;
    });
    if (browser_control_) {
      browser_control_->TearDownAll();
    }
  }
  PublishCapabilities();
}

std::vector<Capability> EdgeService::CapabilitiesForAdvertisement() const {
  auto advertised = capabilities_;
  if (!IsRemoteBrowserControlAllowed()) {
    std::erase_if(advertised, [](const Capability& capability) {
      return capability.name == kBrowserControl;
    });
  }
  return advertised;
}

void EdgeService::PublishCapabilities() {
  if (session_) {
    Send(EncodeCapabilityUpdate(*session_, CapabilitiesForAdvertisement()));
  } else if (socket_) {
    // A hello already queued may name the old manifest. A socket awaiting
    // hello cannot have admitted any calls.
    ResetConnection();
    Connect();
  }
}

void EdgeService::Disconnect() {
  if (closing_) {
    return;
  }
  closing_ = true;
  calls_.clear();
  heartbeat_.Stop();
  handshake_timeout_.Stop();
  // The transport invokes its delegate synchronously. Dispose of it after
  // returning from the callback.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&EdgeService::OnClosed,
                                weak_factory_.GetWeakPtr(), attempt_));
}

void EdgeService::OnClosed(uint64_t attempt) {
  if (attempt != attempt_ || !socket_) {
    return;
  }
  LOG(WARNING) << "Magican Edge disconnected";
  ResetConnection();
  reconnect_.Start(FROM_HERE, backoff_, this, &EdgeService::Connect);
  backoff_ = std::min(kMaxBackoff, backoff_ * 2);
}

void EdgeService::ResetConnection() {
  ++attempt_;
  handshake_timeout_.Stop();
  heartbeat_.Stop();
  calls_.clear();
  if (browser_control_) {
    // Disconnect, reconnect, or another engine, workspace or device: every
    // lane ends, and fresh authority is needed after reconnect. The next
    // hello does not offer browser.control; it comes back with a new
    // generation once the next session's control endpoint is ready.
    browser_control_->Deactivate();
    std::erase_if(capabilities_, [](const Capability& capability) {
      return capability.name == kBrowserControl;
    });
  }
  session_.reset();
  socket_.reset();
  closing_ = false;
}

void EdgeService::OnConnectionError(const std::string&, int, int) {
  Disconnect();
}

void EdgeService::OnDropChannel(bool,
                                uint16_t,
                                const std::string&,
                                std::optional<base::TimeDelta>) {
  Disconnect();
}

void EdgeService::OnError(const std::string&) {
  Disconnect();
}

void EdgeService::OnClose() {
  Disconnect();
}

std::vector<network::mojom::HttpHeaderPtr> EdgeService::GetAdditionalHeaders() {
  std::vector<network::mojom::HttpHeaderPtr> headers;
  headers.push_back(network::mojom::HttpHeader::New(
      "authorization", base::StrCat({"Bearer ", profile_->bearer})));
  headers.push_back(network::mojom::HttpHeader::New("x-magician-device-id",
                                                    profile_->device_id));
  headers.push_back(network::mojom::HttpHeader::New(
      "x-magician-app-version", std::string(version_info::GetVersionNumber())));
  if (!profile_->access_id.empty()) {
    headers.push_back(network::mojom::HttpHeader::New("cf-access-client-id",
                                                      profile_->access_id));
    headers.push_back(network::mojom::HttpHeader::New("cf-access-client-secret",
                                                      profile_->access_secret));
  }
  return headers;
}

std::unique_ptr<EdgeService> CreateEdgeServiceForProfile(
    Profile& profile,
    EdgeCredentialReader& credentials) {
  if (!profile.IsRegularProfile() || profile.IsOffTheRecord()) {
    return nullptr;
  }
  return std::make_unique<EdgeService>(
      credentials,
      base::BindRepeating(
          [](Profile* current) {
            return current->GetDefaultStoragePartition()->GetNetworkContext();
          },
          base::Unretained(&profile)),
      profile.GetDefaultStoragePartition()
          ->GetURLLoaderFactoryForBrowserProcess(),
      profile.GetPrefs(), CreateBrowserControlEnvironment(profile));
}

}  // namespace magican::edge
