// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_pipe.h"

#include <Security/Security.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "base/apple/scoped_cftyperef.h"
#include "base/base_paths.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/path_service.h"
#include "base/run_loop.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/synchronization/lock.h"
#include "base/synchronization/waitable_event.h"
#include "base/task/bind_post_task.h"
#include "base/test/bind.h"
#include "base/test/run_until.h"
#include "base/test/scoped_path_override.h"
#include "base/test/scoped_run_loop_timeout.h"
#include "base/test/test_future.h"
#include "base/test/test_simple_task_runner.h"
#include "base/threading/thread_restrictions.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "chrome/browser/bookmarks/bookmark_model_factory.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/favicon/favicon_service_factory.h"
#include "chrome/browser/magican/common/private_run_dir.h"
#include "chrome/browser/magican/credential/credential_mac_test_support.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/edge/edge_browser.h"
#include "chrome/browser/magican/edge/edge_enrollment.h"
#include "chrome/browser/magican/edge/edge_service.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/sync/magican_sync_key.h"
#include "chrome/browser/magican/sync/magican_sync_routes.h"
#include "chrome/browser/magican/sync/magican_sync_service.h"
#include "chrome/browser/magican/welcome/paired_join_journal.h"
#include "chrome/browser/magican/welcome/paired_sync_join.h"
#include "chrome/browser/magican/welcome/welcome_constants.h"
#include "chrome/browser/magican/welcome/welcome_ui.h"
#include "chrome/browser/magican/welcome/welcome_window.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_test_util.h"
#include "chrome/browser/sync/local_or_syncable_bookmark_sync_service_factory.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/pref_names.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/ui_test_utils.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/testing_pref_service.h"
#include "components/sync/base/server_defined_unique_tags.h"
#include "components/sync/base/unique_position.h"
#include "components/sync/engine/commit_queue.h"
#include "components/sync/engine/data_type_activation_response.h"
#include "components/sync/model/data_type_activation_request.h"
#include "components/sync/protocol/sync.pb.h"
#include "components/sync/test/nigori_test_utils.h"
#include "components/sync_bookmarks/bookmark_sync_service.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "content/public/test/test_navigation_observer.h"
#include "net/base/url_util.h"
#include "net/dns/mock_host_resolver.h"
#include "net/http/http_status_code.h"
#include "net/test/embedded_test_server/create_websocket_handler.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "net/test/embedded_test_server/http_request.h"
#include "net/test/embedded_test_server/http_response.h"
#include "net/test/embedded_test_server/websocket_connection.h"
#include "net/test/embedded_test_server/websocket_handler.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/weak_wrapper_shared_url_loader_factory.h"
#include "services/network/test/test_url_loader_factory.h"
#include "url/origin.h"

namespace magican::edge {
namespace {

constexpr char kBridgePath[] = "/api/magician/v2/edge/bridge";
constexpr char kDevice[] = "device-one";
constexpr char kWorkspace[] = "desk";
constexpr char kCredential[] = "fixture-credential";

class FixtureCredentials : public EdgeCredentialReader {
 public:
  void ReadAuthorizedEdgeProfile(GURL, Callback reply) override {
    std::move(reply).Run(R"({
      "schema_version": 1, "origin": "https://engine.example",
      "device_id": "device-one", "workspace": "desk",
      "token": "fixture-credential", "principal": "owner", "label": "Magican"
    })");
  }
  void RetryEdgeProfileAuthorization(GURL, Callback reply) override {
    std::move(reply).Run(std::nullopt);
  }
  void StoreEdgeProfile(GURL, std::string, MutationCallback reply) override {
    std::move(reply).Run(false);
  }
  void ReadAuthorizedEngineBearer(GURL, Callback reply) override {
    std::move(reply).Run(std::nullopt);
  }
  void DeleteEdgeProfile(GURL, std::string, MutationCallback reply) override {
    std::move(reply).Run(false);
  }
};

class FixtureBridge : public net::test_server::WebSocketHandler {
 public:
  FixtureBridge(base::RepeatingClosure ready,
                scoped_refptr<net::test_server::WebSocketConnection> connection)
      : WebSocketHandler(std::move(connection)), ready_(std::move(ready)) {}

  void OnHandshakeComplete() override { ready_.Run(); }

 private:
  base::RepeatingClosure ready_;
};

void RegisterFixtureBridge(net::test_server::EmbeddedTestServer& server,
                           base::RepeatingClosure ready) {
  server.RegisterUpgradeRequestHandler(net::test_server::CreateWebSocketHandler(
      kBridgePath,
      base::BindRepeating(
          [](base::RepeatingClosure ready,
             scoped_refptr<net::test_server::WebSocketConnection> connection)
              -> std::unique_ptr<net::test_server::WebSocketHandler> {
            return std::make_unique<FixtureBridge>(ready,
                                                   std::move(connection));
          },
          base::BindPostTaskToCurrentDefault(std::move(ready))),
      &server));
}

// A relay-hosted engine (C1 hosted relay, F1): reached at its label host,
// with our relay as its only peer-to-peer route, no LAN origin and an empty
// gateway header set. a.test because the test certificate covers *.a.test.
constexpr char kHostedHost[] = "uvgmhdcagkovedbf.a.test";
constexpr char kHostedRelay[] = "https://relay.a.test./";
constexpr char kHostedBearer[] = "fixture-hosted-token";
constexpr char kHostedTicketId[] = "hosted-ticket";
constexpr char kHostedTicketSecret[] = "hosted-secret";
constexpr char kHostedLocalKey[] =
    "did:key:z6MkjchhfUsD6mV8XFpK8BAgrS5Pn1GHM8iQc6QMdLLDjSuS";
constexpr char kExchangePath[] = "/api/magician/v2/devices/enrollment/exchange";
constexpr char kDevicesMePath[] = "/api/magician/v2/devices/me";
constexpr char kDevicesPagePath[] = "/settings";

// The engine's exchange and devices/me replies, written for the portless
// origin https://uvgmhdcagkovedbf.a.test.
std::string ReadHostedFixture() {
  base::FilePath path;
  std::string json;
  if (!base::PathService::Get(base::DIR_SRC_TEST_DATA_ROOT, &path) ||
      !base::ReadFileToString(path.AppendASCII("chrome")
                                  .AppendASCII("test")
                                  .AppendASCII("data")
                                  .AppendASCII("magican")
                                  .AppendASCII("edge")
                                  .AppendASCII("hosted_relay_engine.json"),
                              &json)) {
    return {};
  }
  return json;
}

std::unique_ptr<net::test_server::HttpResponse> JsonReply(
    net::HttpStatusCode code,
    std::string body = "{}") {
  auto response = std::make_unique<net::test_server::BasicHttpResponse>();
  response->set_code(code);
  response->set_content_type("application/json");
  response->AddCustomHeader("Cache-Control", "no-store, max-age=0");
  response->set_content(body);
  return response;
}

// Runs on the test server's IO thread. `origin` is the served origin, with
// the test server's port, which replaces the fixture's portless origin.
std::unique_ptr<net::test_server::HttpResponse> ServeHostedEngine(
    const std::string& fixture,
    const std::string& origin,
    const net::test_server::HttpRequest& request) {
  const std::string path = request.GetURL().GetPath();
  if (path == kDevicesPagePath) {
    // The server's own Devices page with its one-time Desktop link.
    auto page = std::make_unique<net::test_server::BasicHttpResponse>();
    page->set_content_type("text/html");
    page->set_content(base::StrCat(
        {"<!doctype html><title>Devices</title><a id=\"connect\" ",
         "href=\"magican://connect?base=",
         base::EscapeQueryParamValue(origin, /*use_plus=*/false),
         "&amp;id=", kHostedTicketId, "&amp;secret=", kHostedTicketSecret,
         "&amp;kind=desktop\">Open Magican Desktop</a>"}));
    return page;
  }
  if (path != kExchangePath && path != kDevicesMePath) {
    return nullptr;
  }
  auto documents = base::JSONReader::ReadDict(fixture, base::JSON_PARSE_RFC);
  if (!documents) {
    return JsonReply(net::HTTP_INTERNAL_SERVER_ERROR);
  }
  std::optional<base::DictValue> reply;
  if (path == kExchangePath) {
    auto body =
        base::JSONReader::ReadDict(request.content, base::JSON_PARSE_RFC);
    const auto* id = body ? body->FindString("enrollment_id") : nullptr;
    const auto* secret = body ? body->FindString("secret") : nullptr;
    const auto* device = body ? body->FindString("device_id") : nullptr;
    auto* exchange = documents->FindDict("enrollment_exchange");
    if (request.method != net::test_server::METHOD_POST || !id ||
        *id != kHostedTicketId || !secret || *secret != kHostedTicketSecret ||
        !device || !exchange) {
      return JsonReply(net::HTTP_FORBIDDEN);
    }
    reply = std::move(*exchange);
    reply->Set("device_id", *device);
    reply->SetByDottedPath("outer_gateway_headers.origin", origin);
  } else {
    const auto bearer = request.headers.find("Authorization");
    const auto device = request.headers.find("X-Magician-Device-Id");
    auto* devices_me = documents->FindDict("devices_me");
    if (request.method != net::test_server::METHOD_GET ||
        bearer == request.headers.end() ||
        bearer->second != base::StrCat({"Bearer ", kHostedBearer}) ||
        device == request.headers.end() || !devices_me) {
      return JsonReply(net::HTTP_UNAUTHORIZED);
    }
    reply = std::move(*devices_me);
    reply->Set("device_id", device->second);
  }
  reply->SetByDottedPath("reach.public_origin", origin);
  auto encoded = base::WriteJson(*reply);
  return encoded ? JsonReply(net::HTTP_OK, std::move(*encoded))
                 : JsonReply(net::HTTP_INTERNAL_SERVER_ERROR);
}

// The engine's Edge bridge over the hosted HTTPS origin. It admits the
// enrolled device's bearer, then answers its hello with the session frame
// that EdgeService::OnMessage accepts (edge_protocol.cc DecodeSession).
class HostedBridge : public net::test_server::WebSocketHandler {
 public:
  explicit HostedBridge(
      scoped_refptr<net::test_server::WebSocketConnection> connection)
      : WebSocketHandler(std::move(connection)) {}

  void OnHandshake(const net::test_server::HttpRequest& request) override {
    const auto bearer = request.headers.find("Authorization");
    const auto device = request.headers.find("X-Magician-Device-Id");
    authorized_ = bearer != request.headers.end() &&
                  bearer->second == base::StrCat({"Bearer ", kHostedBearer}) &&
                  device != request.headers.end() && !device->second.empty();
    device_id_ = authorized_ ? device->second : std::string();
  }

  void OnTextMessage(std::string_view message) override {
    if (!authorized_ || accepted_) {
      return;
    }
    auto hello = base::JSONReader::ReadDict(message, base::JSON_PARSE_RFC);
    const auto* type = hello ? hello->FindString("type") : nullptr;
    const auto* device =
        hello ? hello->FindStringByDottedPath("body.device_id") : nullptr;
    if (!type || *type != "hello" || !device || *device != device_id_) {
      return;
    }
    accepted_ = true;
    const auto frame = base::WriteJson(
        base::DictValue()
            .Set("type", "session_accepted")
            .Set("body", base::DictValue()
                             .Set("session_id", "hosted-session")
                             .Set("session_generation", 1)
                             .Set("protocol_version", 1)
                             .Set("lease_duration_ms", 60000)
                             .Set("heartbeat_interval_ms", 20000)
                             .Set("max_in_flight_calls", 8)
                             .Set("server_time_ms",
                                  static_cast<double>(
                                      base::Time::Now()
                                          .InMillisecondsSinceUnixEpoch()))));
    if (frame) {
      connection()->SendTextMessage(*frame);
    }
  }

 private:
  bool authorized_ = false;
  bool accepted_ = false;
  std::string device_id_;
};

void RegisterHostedBridge(net::test_server::EmbeddedTestServer& server) {
  server.RegisterUpgradeRequestHandler(net::test_server::CreateWebSocketHandler(
      kBridgePath,
      base::BindRepeating(
          [](scoped_refptr<net::test_server::WebSocketConnection> connection)
              -> std::unique_ptr<net::test_server::WebSocketHandler> {
            return std::make_unique<HostedBridge>(std::move(connection));
          }),
      &server));
}

// The Keychain stand-in keeps what enrollment stores.
class HostedEdgePlatform : public EdgeBrowserPlatform {
 public:
  HostedEdgePlatform(EdgeConfiguration configuration,
                     std::optional<std::string>* stored)
      : configuration_(std::move(configuration)), stored_(stored) {}

  std::optional<EdgeConfiguration> GetEdgeConfiguration(::Profile&) override {
    return configuration_;
  }
  base::CallbackListSubscription WatchEdgeConfiguration(
      ::Profile&,
      base::RepeatingClosure) override {
    return {};
  }
  void ReadAuthorizedEdgeProfile(GURL, Callback reply) override {
    std::move(reply).Run(*stored_);
  }
  void RetryEdgeProfileAuthorization(GURL, Callback reply) override {
    std::move(reply).Run(*stored_);
  }
  void StoreEdgeProfile(GURL,
                        std::string profile,
                        MutationCallback reply) override {
    *stored_ = std::move(profile);
    std::move(reply).Run(true);
  }
  void ReadAuthorizedEngineBearer(GURL, Callback reply) override {
    std::move(reply).Run(std::nullopt);
  }
  void DeleteEdgeProfile(GURL, std::string, MutationCallback reply) override {
    std::move(reply).Run(false);
  }

 private:
  const EdgeConfiguration configuration_;
  const raw_ptr<std::optional<std::string>> stored_;
};

// Returns the profile that enrollment stored for this paired device.
class StoredCredentials : public EdgeCredentialReader {
 public:
  explicit StoredCredentials(std::string profile)
      : profile_(std::move(profile)) {}

  void ReadAuthorizedEdgeProfile(GURL, Callback reply) override {
    std::move(reply).Run(profile_);
  }
  void RetryEdgeProfileAuthorization(GURL, Callback reply) override {
    std::move(reply).Run(std::nullopt);
  }
  void StoreEdgeProfile(GURL, std::string, MutationCallback reply) override {
    std::move(reply).Run(false);
  }
  void ReadAuthorizedEngineBearer(GURL, Callback reply) override {
    std::move(reply).Run(std::nullopt);
  }
  void DeleteEdgeProfile(GURL, std::string, MutationCallback reply) override {
    std::move(reply).Run(false);
  }

 private:
  const std::string profile_;
};

base::FilePath WriteBrowserOwnerMarker(const base::ScopedTempDir& root) {
  const auto run =
      base::MakeAbsoluteFilePath(root.GetPath()).AppendASCII("run");
  const auto marker = run.AppendASCII(
      ScopedRuntimeOwnerMarker(root.GetPath(), "edge-client.owner"));
  if (!base::CreateDirectory(run) || !base::WriteFile(marker, "browser\n") ||
      !base::SetPosixFilePermissions(marker, 0600)) {
    return {};
  }
  return marker;
}

constexpr char kPersonalSyncProfile[] = "sp_11111111111111111111111111111111";
constexpr char kWorkSyncProfile[] = "sp_22222222222222222222222222222222";
constexpr char kJoinOfferPath[] = "/api/magician/v2/browser-sync/join-offer";
constexpr char kJoinWorkspacesPath[] =
    "/api/magician/v2/browser-sync/join-workspaces";
constexpr char kPairedSyncPrefix[] = "/api/magician/v2/browser-sync/";

std::unique_ptr<net::test_server::HttpResponse> JoinJsonReply(
    net::HttpStatusCode code,
    const base::DictValue& body) {
  return JsonReply(code, base::WriteJson(body).value_or(std::string()));
}

sync::SyncKey FixtureSyncKey(uint8_t seed) {
  sync::SyncKey key;
  key.fill(seed);
  return key;
}

// A loopback hub served on a real fixture lease. Record what the browser sent
// separately from the result it observed so an interrupted response can be
// recovered by the production client with the same attempt metadata.
class JoinLoopbackHub {
 public:
  JoinLoopbackHub(std::string_view workspace,
                  std::string_view set,
                  std::string_view profile_id,
                  std::string_view generation,
                  char stamp,
                  const sync::SyncKey& key)
      : workspace_(workspace),
        device_("device-" + workspace_),
        bearer_("fixture-" + workspace_),
        profile_id_(profile_id),
        profile_prefix_(base::StrCat({kPairedSyncPrefix, profile_id_})),
        offer_(base::DictValue()
                   .Set("principal", "owner")
                   .Set("workspace_id", workspace_)
                   .Set("workspace_label", workspace_)
                   .Set("pipe_stamp", std::string(64, stamp))
                   .Set("binding",
                        base::DictValue()
                            .Set("sign_in_set", set)
                            .Set("workspace_generation", generation))
                   .Set("profile",
                        base::DictValue()
                            .Set("id", profile_id_)
                            .Set("label", workspace_)
                            .Set("confirmed", true)
                            .Set("joined", false))),
        nigori_payload_(MakeNigoriResponse(key)) {}

  bool Start() {
    server_.RegisterRequestHandler(
        base::BindRepeating(&JoinLoopbackHub::Handle, base::Unretained(this)));
    return server_.Start();
  }

  GURL origin() const { return server_.GetURL("/"); }
  const std::string& workspace() const { return workspace_; }
  const std::string& device() const { return device_; }
  const std::string& bearer() const { return bearer_; }

  base::DictValue offer() {
    base::AutoLock lock(lock_);
    return offer_.Clone();
  }

  void SetConfirmed(bool confirmed) {
    base::AutoLock lock(lock_);
    offer_.FindDict("profile")->Set("confirmed", confirmed);
  }

  void DropNextJoinReply() {
    base::AutoLock lock(lock_);
    drop_join_reply_ = true;
  }

  void DropNextNigoriReply() {
    base::AutoLock lock(lock_);
    drop_nigori_reply_ = true;
  }

  void ReplaceGrant(char stamp) {
    base::AutoLock lock(lock_);
    offer_.Set("pipe_stamp", std::string(64, stamp));
  }

  std::vector<std::string> join_posts() {
    base::AutoLock lock(lock_);
    return join_posts_;
  }

  int confirmation_posts() {
    base::AutoLock lock(lock_);
    return confirmation_posts_;
  }

  int nigori_reads() {
    base::AutoLock lock(lock_);
    return nigori_reads_;
  }

  int receipt_reads() {
    base::AutoLock lock(lock_);
    return receipt_reads_;
  }

  void SetRoster(std::string roster) {
    base::AutoLock lock(lock_);
    workspace_roster_ = std::move(roster);
  }

  void DropNextReceiptReply() {
    base::AutoLock lock(lock_);
    drop_receipt_reply_ = true;
  }

  void OnReceiptRead(int read_number, base::OnceClosure callback) {
    base::AutoLock lock(lock_);
    receipt_callback_read_ = read_number;
    receipt_callback_ = std::move(callback);
  }

  // Model the hub's durable receipt after the browser PRE_ process exits.
  void RestoreCommittedReceipt(std::string_view id) {
    base::AutoLock lock(lock_);
    CommitReceipt(id);
  }

 private:
  base::DictValue CommitReceipt(std::string_view id)
      EXCLUSIVE_LOCKS_REQUIRED(lock_) {
    auto receipt =
        base::DictValue()
            .Set("state", "committed")
            .Set("attempt_id", id)
            .Set("pipe_stamp", *offer_.FindString("pipe_stamp"))
            .Set("id", profile_id_)
            .Set("sign_in_binding", offer_.FindDict("binding")->Clone())
            .Set("joined", true);
    receipts_.Set(id, receipt.Clone());
    offer_.FindDict("profile")->Set("joined", true);
    return receipt;
  }

  static std::string MakeNigoriResponse(const sync::SyncKey& key) {
    sync_pb::ClientToServerResponse response;
    response.set_error_code(sync_pb::SyncEnums::SUCCESS);
    auto* updates = response.mutable_get_updates();
    updates->set_changes_remaining(0);
    *updates->add_entries()->mutable_specifics()->mutable_nigori() =
        syncer::BuildCustomPassphraseNigoriSpecifics(
            syncer::Pbkdf2PassphraseKeyParamsForTesting(
                sync::SyncKeyToPassphrase(key)));
    return response.SerializeAsString();
  }

  std::unique_ptr<net::test_server::HttpResponse> Handle(
      const net::test_server::HttpRequest& request) {
    using namespace net::test_server;
    const auto authorization = request.headers.find("Authorization");
    const auto device = request.headers.find("X-Magician-Device-Id");
    if (authorization == request.headers.end() ||
        authorization->second != "Bearer " + bearer_ ||
        device == request.headers.end() || device->second != device_) {
      return JsonReply(net::HTTP_UNAUTHORIZED);
    }

    base::AutoLock lock(lock_);
    const auto path = request.GetURL().GetPath();
    const std::string& stamp = *offer_.FindString("pipe_stamp");
    if (request.method == METHOD_GET && path == kJoinOfferPath) {
      return JoinJsonReply(net::HTTP_OK, offer_);
    }
    if (request.method == METHOD_GET && path == kJoinWorkspacesPath) {
      return JsonReply(net::HTTP_OK, workspace_roster_);
    }
    if (request.method == METHOD_GET &&
        path == profile_prefix_ + "/join-receipt") {
      ++receipt_reads_;
      if (receipt_reads_ == receipt_callback_read_ && receipt_callback_) {
        std::move(receipt_callback_).Run();
      }
      std::string requested_stamp;
      std::string id;
      if (!net::GetValueForKeyInQuery(request.GetURL(), "pipe_stamp",
                                      &requested_stamp) ||
          requested_stamp != stamp ||
          !net::GetValueForKeyInQuery(request.GetURL(), "attempt_id", &id)) {
        return JsonReply(net::HTTP_CONFLICT);
      }
      if (std::exchange(drop_receipt_reply_, false)) {
        return std::make_unique<RawHttpResponse>("", "");
      }
      const auto* receipt = receipts_.FindDict(id);
      if (!receipt) {
        return JoinJsonReply(net::HTTP_NOT_FOUND,
                             base::DictValue()
                                 .Set("state", "not_found")
                                 .Set("pipe_stamp", stamp));
      }
      return JoinJsonReply(net::HTTP_OK, *receipt);
    }
    if (request.method != METHOD_POST) {
      return JsonReply(net::HTTP_NOT_FOUND);
    }
    const bool is_join = path == profile_prefix_ + "/join-verified";
    if (path == profile_prefix_ + "/confirm-binding") {
      ++confirmation_posts_;
      offer_.FindDict("profile")->Set("confirmed", true);
      return JsonReply(net::HTTP_NO_CONTENT);
    }
    if (is_join) {
      // Keep refused writes in the log too. A legacy-shaped POST must fail
      // the assertion even if this fake hub rejected the request.
      join_posts_.push_back(request.content);
    }
    auto body =
        base::JSONReader::ReadDict(request.content, base::JSON_PARSE_RFC);
    const auto* binding = body ? body->FindDict("sign_in_binding") : nullptr;
    const auto* supplied_stamp =
        body ? body->FindString("pipe_stamp") : nullptr;
    if (!binding || *binding != *offer_.FindDict("binding") ||
        !supplied_stamp || *supplied_stamp != stamp) {
      return JsonReply(net::HTTP_CONFLICT);
    }
    if (path == profile_prefix_ + "/nigori-proof") {
      ++nigori_reads_;
      if (std::exchange(drop_nigori_reply_, false)) {
        return std::make_unique<RawHttpResponse>("", "");
      }
      auto response = std::make_unique<BasicHttpResponse>();
      response->set_content_type("application/octet-stream");
      response->set_content(nigori_payload_);
      return response;
    }
    if (!is_join) {
      return JsonReply(net::HTTP_NOT_FOUND);
    }
    const auto* id = body->FindString("attempt_id");
    if (!id || !base::Uuid::ParseLowercase(*id).is_valid()) {
      return JsonReply(net::HTTP_BAD_REQUEST);
    }
    auto receipt = CommitReceipt(*id);
    if (std::exchange(drop_join_reply_, false)) {
      return std::make_unique<RawHttpResponse>("", "");
    }
    return JoinJsonReply(net::HTTP_OK, receipt);
  }

  const std::string workspace_;
  const std::string device_;
  const std::string bearer_;
  const std::string profile_id_;
  const std::string profile_prefix_;
  base::Lock lock_;
  base::DictValue offer_ GUARDED_BY(lock_);
  std::string workspace_roster_ GUARDED_BY(lock_) = R"([
    {"workspace_id":"default","display_name":"Personal","sign_in_set":"personal"},
    {"workspace_id":"work","display_name":"Work","sign_in_set":"work"}
  ])";
  base::DictValue receipts_ GUARDED_BY(lock_);
  std::vector<std::string> join_posts_ GUARDED_BY(lock_);
  int confirmation_posts_ GUARDED_BY(lock_) = 0;
  bool drop_join_reply_ GUARDED_BY(lock_) = false;
  bool drop_nigori_reply_ GUARDED_BY(lock_) = false;
  bool drop_receipt_reply_ GUARDED_BY(lock_) = false;
  int nigori_reads_ GUARDED_BY(lock_) = 0;
  int receipt_reads_ GUARDED_BY(lock_) = 0;
  int receipt_callback_read_ GUARDED_BY(lock_) = 0;
  base::OnceClosure receipt_callback_ GUARDED_BY(lock_);
  const std::string nigori_payload_;
  net::EmbeddedTestServer server_;
};

// Use the named credential backend with a disposable file Keychain, without
// changing the default Keychain or reading or writing any real sync keys.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
class JoinTestKeychain {
 public:
  ~JoinTestKeychain() {
    if (keychain_) {
      credential::SetKeychainForTesting(nullptr);
      EXPECT_EQ(errSecSuccess, SecKeychainDelete(keychain_.get()));
    }
  }

  bool Create(const base::FilePath& path) {
    constexpr char kPassword[] = "pr44-test";
    if (SecKeychainCreate(path.value().c_str(), sizeof(kPassword) - 1,
                          kPassword, /*promptUser=*/false,
                          /*initialAccess=*/nullptr,
                          keychain_.InitializeInto()) != errSecSuccess ||
        SecKeychainUnlock(keychain_.get(), sizeof(kPassword) - 1, kPassword,
                          /*usePassword=*/true) != errSecSuccess) {
      return false;
    }
    credential::SetKeychainForTesting(keychain_.get());
    return true;
  }

 private:
  base::apple::ScopedCFTypeRef<SecKeychainRef> keychain_;
};
#pragma clang diagnostic pop

// This fixture publishes a remote initial snapshot to the real bookmark
// processor. Welcome still owns model flush, completion prefs and the
// pending-to-completed journal transition.
class FixtureBookmarkCommitQueue : public syncer::CommitQueue {
 public:
  void NudgeForCommit() override {}
};

void SeedBookmarkJoinWitness(Profile& owner, const std::string& attempt) {
  ASSERT_TRUE(BookmarkModelFactory::GetForBrowserContext(&owner));
  auto* bookmarks =
      LocalOrSyncableBookmarkSyncServiceFactory::GetForProfile(&owner);
  ASSERT_TRUE(bookmarks);
  ASSERT_TRUE(base::test::RunUntil([&] {
    return bookmarks->bookmark_model_view() &&
           bookmarks->bookmark_model_view()->loaded();
  }));
  auto* favicon = FaviconServiceFactory::GetForProfile(
      &owner, ServiceAccessType::EXPLICIT_ACCESS);
  ASSERT_TRUE(favicon);
  auto delegate = bookmarks->GetBookmarkSyncControllerDelegate(favicon);
  ASSERT_TRUE(delegate);
  auto* processor =
      static_cast<sync_bookmarks::BookmarkDataTypeProcessor*>(delegate.get());
  base::test::TestFuture<sync_bookmarks::BookmarkSyncService::JoinResult>
      finish;
  ASSERT_TRUE(bookmarks->PrepareInitialBookmarkJoin(
      sync_bookmarks::BookmarkSyncService::JoinDisposition::kKeep,
      base::BindRepeating([] { return true; }), finish.GetCallback(), attempt));

  constexpr char kCacheGuid[] = "pr44-bookmark-fixture";
  syncer::DataTypeActivationRequest request;
  request.cache_guid = kCacheGuid;
  request.error_handler = base::BindRepeating([](const syncer::ModelError&) {
    ADD_FAILURE() << "The fixture bookmark snapshot failed.";
  });
  base::test::TestFuture<std::unique_ptr<syncer::DataTypeActivationResponse>>
      activation;
  processor->OnSyncStarting(request, activation.GetCallback());
  ASSERT_TRUE(activation.Get());
  processor->ConnectSync(std::make_unique<FixtureBookmarkCommitQueue>());
  const auto position = syncer::UniquePosition::InitialPosition(
      syncer::UniquePosition::RandomSuffix());
  syncer::UpdateResponseDataList updates;
  for (const char* tag : {syncer::kBookmarkBarTag, syncer::kOtherBookmarksTag,
                          syncer::kSyncedBookmarksTag}) {
    syncer::UpdateResponseData node;
    const auto guid = base::Uuid::GenerateRandomV4().AsLowercaseString();
    node.entity.id = tag;
    node.entity.legacy_parent_id = "root";
    node.entity.server_defined_unique_tag = tag;
    node.entity.originator_client_item_id = guid;
    node.response_version = 1;
    auto* meta = node.entity.specifics.mutable_bookmark();
    meta->set_guid(guid);
    meta->set_type(sync_pb::BookmarkSpecifics::FOLDER);
    *meta->mutable_unique_position() = position.ToProto();
    updates.push_back(std::move(node));
  }
  sync_pb::DataTypeState state;
  state.set_cache_guid(kCacheGuid);
  state.set_initial_sync_state(
      sync_pb::DataTypeState_InitialSyncState_INITIAL_SYNC_DONE);
  processor->OnUpdateReceived(state, std::move(updates), std::nullopt);
  EXPECT_EQ(sync_bookmarks::BookmarkSyncService::JoinResult::kApplied,
            finish.Get());
  ASSERT_TRUE(bookmarks->HasCompletedJoinAttempt(attempt));
  processor->DisconnectSync();
}

bool WriteJoinResumeMarker(const base::FilePath& owner) {
  return base::WriteFile(
      owner.AppendASCII("Preferences"),
      R"({"magican":{"sync":{"resume_paired_join_plan":true}}})");
}

const base::DictValue* FindJournalRow(const base::DictValue& journal,
                                      std::string_view workspace) {
  const auto* rows = journal.FindList("attempts");
  if (!rows) {
    return nullptr;
  }
  for (const auto& entry : *rows) {
    const auto* row = entry.GetIfDict();
    const auto* value = row ? row->FindString("workspace") : nullptr;
    if (value && *value == workspace) {
      return row;
    }
  }
  return nullptr;
}

}  // namespace

class EdgePipeBrowserTest : public InProcessBrowserTest {
 protected:
  scoped_refptr<iroh::VerifiedPipeLease> MakeFixtureLease(
      const GURL& endpoint,
      const iroh::PipeTarget& target,
      uint64_t generation) {
    // EmbeddedTestServer owns the listening port in place of the helper.
    return base::WrapRefCounted(new iroh::VerifiedPipeLease(
        base::ScopedFD(), endpoint, target.server_id, target.peer_node_id,
        generation));
  }

  EdgeSyncPipeAccess MakeJoinAccess(const JoinLoopbackHub& hub,
                                    const base::FilePath& owner,
                                    uint64_t generation) {
    EdgeSyncPipeAccess access;
    access.lease =
        MakeFixtureLease(hub.origin(),
                         iroh::PipeTarget{.server_id = "fixture-server",
                                          .peer_node_id = "fixture-peer"},
                         generation);
    access.owner_profile_path = owner;
    access.engine_origin = GURL("https://engine.example/");
    access.principal = "owner";
    access.workspace = hub.workspace();
    access.device_id = hub.device();
    access.bearer = hub.bearer();
    return access;
  }

  void RetireFixtureLease(const EdgeSyncPipeAccess& access) {
    access.lease->live_.store(false);
  }

  content::WebContents* OpenPackagedWelcome(Profile& owner,
                                            bool first_run = false) {
    const base::CommandLine startup(base::CommandLine::NO_PROGRAM);
    if (first_run) {
      welcome::PrepareFirstRunWelcome(owner, startup, /*is_first_run=*/true);
    }
    content::WebContentsAddedObserver opened;
    {
      // Confine the startup install-event lookup to this fixture.
      base::ScopedAllowBlockingForTesting allow_blocking;
      const base::ScopedPathOverride executable(
          base::FILE_EXE, owner.GetPath().AppendASCII("fixture-browser"),
          /*should_skip_check=*/true);
      welcome::MaybeShowWelcomeOnStartup(owner, startup,
                                         /*allow_dev_preview=*/false);
    }
    base::test::ScopedRunLoopTimeout timeout(FROM_HERE, base::Seconds(5));
    auto* contents = opened.GetWebContents();
    if (!contents || !content::WaitForLoadStop(contents)) {
      return nullptr;
    }
    return contents;
  }
};

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       PairedJoinVerifyNeverAdmitsUnjoinedMembership) {
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedAllowBaseSyncPrimitivesForTesting allow_transport_wait;
  base::ScopedTempDir owner;
  ASSERT_TRUE(owner.CreateUniqueTempDir());
  const auto key = FixtureSyncKey(1);
  JoinLoopbackHub primary("default", "personal", kPersonalSyncProfile, "one",
                          'a', key);
  ASSERT_TRUE(primary.Start());
  auto access = MakeJoinAccess(primary, owner.GetPath(), 1);
  using State = welcome::VerifiedPairedSyncCode::State;

  primary.DropNextNigoriReply();
  EXPECT_EQ(welcome::VerifyPairedSyncCode(access, primary.offer(), key).state,
            State::kUnavailable);
  EXPECT_EQ(
      welcome::VerifyPairedSyncCode(access, primary.offer(), FixtureSyncKey(2))
          .state,
      State::kWrongCode);
  const auto verified =
      welcome::VerifyPairedSyncCode(access, primary.offer(), key);
  EXPECT_EQ(verified.state, State::kVerified);
  EXPECT_EQ(verified.key, key);
  EXPECT_EQ(primary.nigori_reads(), 3);
  EXPECT_TRUE(primary.join_posts().empty());
  EXPECT_EQ(welcome::ReadPairedJoinJournal(owner.GetPath()).state,
            welcome::PairedJournalState::kAbsent);
  EXPECT_FALSE(base::PathExists(owner.GetPath().AppendASCII("Preferences")));
}

IN_PROC_BROWSER_TEST_F(
    EdgePipeBrowserTest,
    PairedJoinRecoveryKeepsExactReceiptsAndReplaysOnlyMissing) {
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedAllowBaseSyncPrimitivesForTesting allow_transport_wait;
  base::ScopedTempDir owner;
  ASSERT_TRUE(owner.CreateUniqueTempDir());
  ASSERT_TRUE(WriteJoinResumeMarker(owner.GetPath()));
  JoinLoopbackHub primary("default", "personal", kPersonalSyncProfile, "one",
                          'a', FixtureSyncKey(1));
  JoinLoopbackHub secondary("work", "work", kWorkSyncProfile, "two", 'b',
                            FixtureSyncKey(2));
  ASSERT_TRUE(primary.Start());
  ASSERT_TRUE(secondary.Start());
  auto personal_pipe = MakeJoinAccess(primary, owner.GetPath(), 1);
  auto work_pipe = MakeJoinAccess(secondary, owner.GetPath(), 2);
  auto primary_offer = primary.offer();
  const auto selection = base::ListValue().Append("default").Append("work");
  std::vector<welcome::PairedWorkspaceEnrollment> secondaries;
  secondaries.emplace_back(work_pipe, secondary.offer());
  const auto modes =
      base::DictValue().Set("personal", false).Set("work", false);

  secondary.DropNextJoinReply();
  std::string journal;
  EXPECT_EQ(welcome::JoinPairedMemberships(
                secondaries, selection, personal_pipe, primary_offer, false,
                modes, base::DictValue(),
                base::MakeRefCounted<welcome::PairedJoinAttempt>(), &journal),
            welcome::PairedJoinOutcome::kMayHaveWritten);
  ASSERT_EQ(secondary.join_posts().size(), 1u);
  EXPECT_TRUE(primary.join_posts().empty());
  const auto saved = welcome::ReadPairedJoinJournal(owner.GetPath());
  ASSERT_EQ(saved.state, welcome::PairedJournalState::kPresent);
  EXPECT_EQ(saved.record, journal);
  const auto plan = base::JSONReader::ReadDict(journal, base::JSON_PARSE_RFC);
  ASSERT_TRUE(plan);
  const auto* primary_row = FindJournalRow(*plan, "default");
  ASSERT_TRUE(primary_row);
  ASSERT_TRUE(primary_row->FindString("attempt_id"));
  ASSERT_TRUE(primary_row->FindString("pipe_stamp"));
  ASSERT_TRUE(primary_row->FindDict("binding"));

  // A change in the last offer must stop recovery before it queries or
  // replays any earlier row, even when that earlier write already committed.
  primary.ReplaceGrant('d');
  EXPECT_FALSE(welcome::ReconcilePairedJoinJournal(
      owner.GetPath(), {personal_pipe, work_pipe}, selection, primary_offer,
      false, base::MakeRefCounted<welcome::PairedJoinAttempt>(), true));
  EXPECT_EQ(secondary.receipt_reads(), 0);
  EXPECT_EQ(secondary.join_posts().size(), 1u);
  EXPECT_TRUE(primary.join_posts().empty());
  EXPECT_EQ(welcome::ReadPairedJoinJournal(owner.GetPath()).record, journal);
  primary.ReplaceGrant('a');

  // Use a fresh attempt object and reopen the original durable record. The
  // committed secondary must only be looked up and the missing primary must
  // be sent with its original, previously persisted ID and binding.
  const auto reordered = base::ListValue().Append("work").Append("default");
  auto recovered = welcome::ReconcilePairedJoinJournal(
      owner.GetPath(), {personal_pipe, work_pipe}, reordered, primary.offer(),
      false, base::MakeRefCounted<welcome::PairedJoinAttempt>(),
      /*allow_replay=*/true);
  ASSERT_TRUE(recovered);
  EXPECT_EQ(recovered->first, journal);
  ASSERT_EQ(recovered->second.size(), 2u);
  EXPECT_EQ(secondary.join_posts().size(), 1u);
  const auto primary_posts = primary.join_posts();
  ASSERT_EQ(primary_posts.size(), 1u);
  const auto sent =
      base::JSONReader::ReadDict(primary_posts.front(), base::JSON_PARSE_RFC);
  ASSERT_TRUE(sent);
  ASSERT_TRUE(sent->FindString("attempt_id"));
  ASSERT_TRUE(sent->FindString("pipe_stamp"));
  ASSERT_TRUE(sent->FindDict("sign_in_binding"));
  EXPECT_EQ(*sent->FindString("attempt_id"),
            *primary_row->FindString("attempt_id"));
  EXPECT_EQ(*sent->FindString("pipe_stamp"),
            *primary_row->FindString("pipe_stamp"));
  EXPECT_EQ(*sent->FindDict("sign_in_binding"),
            *primary_row->FindDict("binding"));
  EXPECT_EQ(welcome::ReadPairedJoinJournal(owner.GetPath()).record, journal);

  // Workspace, peer, server and device are unchanged. A different grant must
  // not use the earlier receipt. Keep the actual old lease in the result and
  // require fresh proof when the original stamp becomes reachable again.
  auto proved_work = std::ranges::find_if(
      recovered->second,
      [](const auto& row) { return row.first.workspace == "work"; });
  ASSERT_NE(proved_work, recovered->second.end());
  EXPECT_EQ(proved_work->first.lease, work_pipe.lease);
  RetireFixtureLease(work_pipe);
  EXPECT_FALSE(proved_work->first.lease->IsLive());
  secondary.ReplaceGrant('c');
  auto replacement = MakeJoinAccess(secondary, owner.GetPath(), 3);
  EXPECT_FALSE(welcome::ReconcilePairedJoinJournal(
      owner.GetPath(), {personal_pipe, replacement}, selection, primary.offer(),
      false, base::MakeRefCounted<welcome::PairedJoinAttempt>(), true));
  EXPECT_EQ(welcome::ReadPairedJoinJournal(owner.GetPath()).record, journal);
  EXPECT_EQ(secondary.join_posts().size(), 1u);
  const int secondary_receipts = secondary.receipt_reads();
  secondary.ReplaceGrant('b');
  auto rebound = welcome::ReconcilePairedJoinJournal(
      owner.GetPath(), {personal_pipe, replacement}, selection, primary.offer(),
      false, base::MakeRefCounted<welcome::PairedJoinAttempt>(), true);
  ASSERT_TRUE(rebound);
  EXPECT_EQ(secondary.receipt_reads(), secondary_receipts + 1);
  EXPECT_EQ(secondary.join_posts().size(), 1u);
  EXPECT_EQ(primary.join_posts().size(), 1u);
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       PRE_PairedJoinJournalSurfacesWelcomeAfterRestart) {
  if (!welcome::HasWelcomeAssets()) {
    GTEST_SKIP() << "Packaged Welcome assets are required.";
  }
  Profile* owner = GetProfile();
  owner->GetPrefs()->SetBoolean(sync::kResumePairedJoinPlanPref, true);
  base::RunLoop saved;
  owner->GetPrefs()->CommitPendingWrite(saved.QuitClosure());
  saved.Run();

  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedAllowBaseSyncPrimitivesForTesting allow_transport_wait;
  EXPECT_FALSE(
      owner->GetPrefs()->GetBoolean(sync::kResumePairedBookmarkJoinPref));
  EXPECT_TRUE(
      owner->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).empty());
  ASSERT_TRUE(welcome::VerifyPairedJoinResume(owner->GetPath()));

  JoinLoopbackHub primary("default", "personal", kPersonalSyncProfile, "one",
                          'a', FixtureSyncKey(1));
  JoinLoopbackHub secondary("work", "work", kWorkSyncProfile, "two", 'b',
                            FixtureSyncKey(2));
  ASSERT_TRUE(primary.Start());
  ASSERT_TRUE(secondary.Start());
  const auto personal_pipe = MakeJoinAccess(primary, owner->GetPath(), 1);
  const auto work_pipe = MakeJoinAccess(secondary, owner->GetPath(), 2);
  std::vector<welcome::PairedWorkspaceEnrollment> secondaries;
  secondaries.emplace_back(work_pipe, secondary.offer());
  primary.DropNextJoinReply();
  std::string journal;
  EXPECT_EQ(welcome::JoinPairedMemberships(
                secondaries, base::ListValue().Append("default").Append("work"),
                personal_pipe, primary.offer(), false,
                base::DictValue().Set("personal", false).Set("work", true),
                base::DictValue().Set("work", "replace"),
                base::MakeRefCounted<welcome::PairedJoinAttempt>(), &journal),
            welcome::PairedJoinOutcome::kMayHaveWritten);
  ASSERT_EQ(primary.join_posts().size(), 1u);
  ASSERT_EQ(secondary.join_posts().size(), 1u);
  EXPECT_EQ(primary.offer().FindDict("profile")->FindBool("joined"), true);
  EXPECT_EQ(secondary.offer().FindDict("profile")->FindBool("joined"), true);
  EXPECT_FALSE(journal.empty());
  EXPECT_EQ(welcome::ReadPairedJoinJournal(owner->GetPath()).record, journal);
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       PairedJoinJournalSurfacesWelcomeAfterRestart) {
  if (!welcome::HasWelcomeAssets()) {
    GTEST_SKIP() << "Packaged Welcome assets are required.";
  }
  Profile* owner = GetProfile();
  ASSERT_TRUE(owner->GetPrefs()->GetBoolean(sync::kResumePairedJoinPlanPref));
  EXPECT_FALSE(
      owner->GetPrefs()->GetBoolean(sync::kResumePairedBookmarkJoinPref));
  EXPECT_TRUE(
      owner->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).empty());

  base::ScopedAllowBlockingForTesting allow_blocking;
  const auto saved = welcome::ReadPairedJoinJournal(owner->GetPath());
  ASSERT_EQ(saved.state, welcome::PairedJournalState::kPresent);
  const auto plan =
      base::JSONReader::ReadDict(saved.record, base::JSON_PARSE_RFC);
  ASSERT_TRUE(plan);
  JoinLoopbackHub primary("default", "personal", kPersonalSyncProfile, "one",
                          'a', FixtureSyncKey(1));
  JoinLoopbackHub secondary("work", "work", kWorkSyncProfile, "two", 'b',
                            FixtureSyncKey(2));
  for (auto* hub : {&primary, &secondary}) {
    const auto* row = FindJournalRow(*plan, hub->workspace());
    ASSERT_TRUE(row);
    const auto* id = row->FindString("attempt_id");
    ASSERT_TRUE(id);
    hub->RestoreCommittedReceipt(*id);
    ASSERT_TRUE(hub->Start());
  }
  const auto personal_pipe = MakeJoinAccess(primary, owner->GetPath(), 3);
  const auto work_pipe = MakeJoinAccess(secondary, owner->GetPath(), 4);
  const auto replacement = MakeJoinAccess(secondary, owner->GetPath(), 5);
  bool replace_after_receipt = true;
  auto roster = OverrideLiveSyncPipeAccessesForTesting(
      base::BindLambdaForTesting([&]() -> std::vector<EdgeSyncPipeAccess> {
        return {personal_pipe,
                replace_after_receipt && secondary.receipt_reads() > 0
                    ? replacement
                    : work_pipe};
      }));

  auto* contents = OpenPackagedWelcome(*owner);
  ASSERT_TRUE(contents);
  ASSERT_TRUE(welcome::IsPackagedWelcomeWindow(*contents));
  ASSERT_EQ(contents->GetLastCommittedURL(), GURL(welcome::kWelcomeUrl));
  ASSERT_EQ(kPersonalSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('personal', 'default').then(value => value.profileId)
  )"));
  // The new document has no in-memory bookmark choice. Restore it from
  // the durable plan even though the fresh browser has no Work bookmarks.
  EXPECT_EQ("default,work|false,true|replace", content::EvalJs(contents, R"(
    magicanWelcome.join.readRecovery().then(plan => [
      plan.workspaceIds.join(','),
      [plan.setModes.personal, plan.setModes.work].join(','),
      plan.bookmarkChoices.work
    ].join('|'))
  )"));
  const char kFinish[] = R"(
    magicanWelcome.join.finish(['default', 'work'], {personal: false, work: true}).catch(error => error.code)
  )";
  // The worker received both receipts over the captured roster. Before the
  // UI can stage, its live roster has a replacement Work lease with the
  // same tuple and stamp. It must not substitute it for the captured lease.
  EXPECT_EQ("sync_outcome_unknown", content::EvalJs(contents, kFinish));
  EXPECT_EQ(primary.receipt_reads(), 1);
  EXPECT_EQ(secondary.receipt_reads(), 1);
  EXPECT_TRUE(
      owner->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).empty());
  EXPECT_EQ(welcome::ReadPairedJoinJournal(owner->GetPath()).record,
            saved.record);

  replace_after_receipt = false;
  // After restart the picker may enumerate the same two rows in a
  // different order. Bind to Work now, yet recover the recorded primary
  // and exact receipts instead of promoting Work or issuing a new POST.
  ASSERT_EQ(kWorkSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('work', 'work')
      .then(value => value.profileId)
  )"));
  EXPECT_EQ("wrong_code", content::EvalJs(contents, R"(
    magicanWelcome.join.finish(['work', 'default'], {work: true, personal: false})
      .catch(error => error.code)
  )"));
  EXPECT_EQ(primary.receipt_reads(), 2);
  EXPECT_EQ(secondary.receipt_reads(), 2);
  EXPECT_EQ(primary.nigori_reads(), 0);
  EXPECT_EQ(secondary.nigori_reads(), 0);
  EXPECT_TRUE(primary.join_posts().empty());
  EXPECT_TRUE(secondary.join_posts().empty());
  EXPECT_TRUE(owner->GetPrefs()->GetBoolean(sync::kResumePairedJoinPlanPref));
  EXPECT_TRUE(
      owner->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).empty());
  EXPECT_EQ(welcome::ReadPairedJoinJournal(owner->GetPath()).record,
            saved.record);
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       PRE_WelcomeResumesAllSkippedPlanAfterRestart) {
  if (!welcome::HasWelcomeAssets()) {
    GTEST_SKIP() << "Packaged Welcome assets are required.";
  }
  Profile* owner = GetProfile();
  JoinLoopbackHub hub("default", "personal", kPersonalSyncProfile, "one", 'a',
                      FixtureSyncKey(1));
  ASSERT_TRUE(hub.Start());
  const auto access = MakeJoinAccess(hub, owner->GetPath(), 1);
  auto roster =
      OverrideLiveSyncPipeAccessesForTesting(base::BindLambdaForTesting(
          [&] { return std::vector<EdgeSyncPipeAccess>{access}; }));
  auto* contents = OpenPackagedWelcome(*owner, /*first_run=*/true);
  ASSERT_TRUE(contents);
  ASSERT_EQ(kPersonalSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('personal', 'default')
      .then(value => value.profileId)
  )"));
  hub.DropNextJoinReply();
  ASSERT_EQ("sync_outcome_unknown", content::EvalJs(contents, R"(
    magicanWelcome.join.finish(['default'], {personal: false})
      .catch(error => error.code)
  )"));
  EXPECT_EQ(1u, hub.join_posts().size());
  EXPECT_EQ(0, hub.nigori_reads());
  EXPECT_TRUE(owner->GetPrefs()->GetBoolean(sync::kResumePairedJoinPlanPref));
  EXPECT_TRUE(
      owner->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).empty());
  EXPECT_FALSE(sync::ActiveSyncSettings(*owner));
  base::ScopedAllowBlockingForTesting allow_blocking;
  EXPECT_EQ(welcome::PairedJournalState::kPresent,
            welcome::ReadPairedJoinJournal(owner->GetPath()).state);
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       WelcomeResumesAllSkippedPlanAfterRestart) {
  if (!welcome::HasWelcomeAssets()) {
    GTEST_SKIP() << "Packaged Welcome assets are required.";
  }
  Profile* owner = GetProfile();
  ASSERT_TRUE(owner->GetPrefs()->GetBoolean(sync::kResumePairedJoinPlanPref));
  EXPECT_TRUE(
      owner->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).empty());
  EXPECT_FALSE(sync::ActiveSyncSettings(*owner));

  base::ScopedAllowBlockingForTesting allow_blocking;
  const auto saved = welcome::ReadPairedJoinJournal(owner->GetPath());
  ASSERT_EQ(welcome::PairedJournalState::kPresent, saved.state);
  const auto plan =
      base::JSONReader::ReadDict(saved.record, base::JSON_PARSE_RFC);
  ASSERT_TRUE(plan);
  const auto* row = FindJournalRow(*plan, "default");
  ASSERT_TRUE(row);
  const auto* id = row->FindString("attempt_id");
  ASSERT_TRUE(id);

  JoinLoopbackHub hub("default", "personal", kPersonalSyncProfile, "one", 'a',
                      FixtureSyncKey(1));
  hub.RestoreCommittedReceipt(*id);
  ASSERT_TRUE(hub.Start());
  const auto access = MakeJoinAccess(hub, owner->GetPath(), 2);
  auto roster =
      OverrideLiveSyncPipeAccessesForTesting(base::BindLambdaForTesting(
          [&] { return std::vector<EdgeSyncPipeAccess>{access}; }));
  auto* contents = OpenPackagedWelcome(*owner);
  ASSERT_TRUE(contents);
  ASSERT_TRUE(welcome::IsPackagedWelcomeWindow(*contents));
  ASSERT_EQ(GURL(welcome::kWelcomeUrl), contents->GetLastCommittedURL());
  EXPECT_EQ("default|personal|false", content::EvalJs(contents, R"(
    magicanWelcome.join.readRecovery().then(plan =>
      [plan.primaryWorkspaceId, plan.primarySignInSet,
       plan.setModes.personal].join('|'))
  )"));
  // This is the read-only binding step used by packaged Welcome to resume
  // saved Skip intent. It uses the recorded primary, with no code step.
  ASSERT_EQ(kPersonalSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readRecovery()
      .then(plan => magicanWelcome.join.readSyncBinding(
        plan.primarySignInSet, plan.primaryWorkspaceId))
      .then(binding => binding.profileId)
  )"));
  const char kFinish[] = R"(
    magicanWelcome.join.finish(['default'], {personal: false})
      .catch(error => error.code)
  )";
  // Stop its first recovery at the real receipt lookup, before the
  // production path would try to relaunch for local activation.
  hub.DropNextReceiptReply();
  ASSERT_EQ("sync_outcome_unknown", content::EvalJs(contents, kFinish));
  EXPECT_EQ(1, hub.receipt_reads());
  EXPECT_EQ(0, hub.nigori_reads());
  EXPECT_TRUE(hub.join_posts().empty());
  EXPECT_EQ(saved.record,
            welcome::ReadPairedJoinJournal(owner->GetPath()).record);
  EXPECT_TRUE(
      owner->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).empty());

  const auto target =
      welcome::ResolvePairedBookmarkTarget(*owner, hub.offer(), access);
  ASSERT_TRUE(target);
  auto* local_state = g_browser_process->local_state();
  auto mappings =
      local_state->GetDict(prefs::kMagicanWorkspaceProfiles).Clone();
  mappings.Set(target->mapping_key, target->directory);
  local_state->SetDict(prefs::kMagicanWorkspaceProfiles, std::move(mappings));
  auto* prefs = owner->GetPrefs();
  prefs->SetDict(sync::kPairedBookmarkJoinPref, target->pending.Clone());
  prefs->SetDict(sync::kSyncPipeScopePref, target->pending.Clone());
  prefs->SetString(sync::kSyncProfileIdPref, target->sync_id);
  prefs->SetString(sync::kSyncRoutePref, sync::kRoutePipe);
  prefs->SetBoolean("sync.enable_local_sync_backend", true);
  // Initialize the staged transport as it would be loaded after relaunch.
  // The same all-Skip Finish must settle without any enrollment or key step.
  MaybeStartEdgeBrowser(*g_browser_process->profile_manager());
  ASSERT_TRUE(sync::CreateTransportFactory(*owner, "PR44 all-Skip test"));
  EXPECT_EQ("applied", content::EvalJs(contents, kFinish));
  EXPECT_GE(hub.receipt_reads(), 3);
  EXPECT_EQ(0, hub.nigori_reads());
  EXPECT_TRUE(hub.join_posts().empty());
  EXPECT_FALSE(prefs->GetBoolean(sync::kResumePairedJoinPlanPref));
  const auto complete = welcome::ReadPairedJoinJournal(owner->GetPath());
  EXPECT_EQ(welcome::PairedJournalState::kCompleted, complete.state);
  EXPECT_EQ(saved.record, complete.record);
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       WelcomeLegacyBookmarkActionsCannotBypassFinish) {
  if (!welcome::HasWelcomeAssets()) {
    GTEST_SKIP() << "Packaged Welcome assets are required.";
  }
  Profile* owner = GetProfile();
  const auto key = FixtureSyncKey(1);
  JoinLoopbackHub hub("default", "personal", kPersonalSyncProfile, "one", 'a',
                      key);
  ASSERT_TRUE(hub.Start());
  const auto pipe = MakeJoinAccess(hub, owner->GetPath(), 1);
  auto roster =
      OverrideLiveSyncPipeAccessesForTesting(base::BindLambdaForTesting(
          [&] { return std::vector<EdgeSyncPipeAccess>{pipe}; }));
  auto* contents = OpenPackagedWelcome(*owner, /*first_run=*/true);
  ASSERT_TRUE(contents);
  ASSERT_EQ(kPersonalSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('personal', 'default')
      .then(value => value.profileId)
  )"));
  ASSERT_EQ("ok", content::EvalJs(
                      contents,
                      content::JsReplace(
                          "magicanWelcome.join.submitCode('personal', $1, $2)",
                          kPersonalSyncProfile, sync::SyncKeyToCode(key))));

  // Calling the old native operations directly must hit request rejection
  // even with a verified key in this handler. There is no durable Finish.
  EXPECT_EQ("undefined,undefined", content::EvalJs(contents, R"(
    [typeof magicanWelcome.pairedSyncBinding.applyBookmarks,
     typeof magicanWelcome.pairedSyncBinding.restartSync].join(',')
  )"));
  const auto call_retired = [&](std::string_view action, base::DictValue args) {
    return content::EvalJs(contents,
                           content::JsReplace(R"(
      import('chrome://resources/js/cr.js').then(({sendWithPromise}) =>
        sendWithPromise('magicanWelcomeInvoke', $1, $2))
        .then(reply => reply.error?.code)
    )",
                                              action, std::move(args)));
  };
  const auto id = base::Uuid::GenerateRandomV4().AsLowercaseString();
  EXPECT_EQ("invalid_request",
            call_retired(
                "applyPairedBookmarks",
                base::DictValue().Set("offerId", id).Set("choice", "replace")));
  EXPECT_EQ(
      "invalid_request",
      call_retired("restartPairedSync", base::DictValue().Set("offerId", id)));
  EXPECT_TRUE(
      owner->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).empty());
  EXPECT_TRUE(owner->GetPrefs()->GetDict(sync::kSyncPipeScopePref).empty());
  EXPECT_FALSE(sync::ActiveSyncSettings(*owner));
  EXPECT_TRUE(hub.join_posts().empty());
  base::ScopedAllowBlockingForTesting allow_blocking;
  EXPECT_EQ(welcome::ReadPairedJoinJournal(owner->GetPath()).state,
            welcome::PairedJournalState::kAbsent);
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       WelcomeVerifiesDistinctCodesBeforeMembership) {
  if (!welcome::HasWelcomeAssets()) {
    GTEST_SKIP() << "Packaged Welcome assets are required.";
  }
  Profile* owner = GetProfile();
  const auto personal_key = FixtureSyncKey(1);
  const auto work_key = FixtureSyncKey(2);
  JoinLoopbackHub personal("default", "personal", kPersonalSyncProfile, "one",
                           'a', personal_key);
  JoinLoopbackHub work("work", "work", kWorkSyncProfile, "two", 'b', work_key);
  ASSERT_TRUE(personal.Start());
  ASSERT_TRUE(work.Start());
  const auto personal_pipe = MakeJoinAccess(personal, owner->GetPath(), 1);
  const auto work_pipe = MakeJoinAccess(work, owner->GetPath(), 2);
  auto roster =
      OverrideLiveSyncPipeAccessesForTesting(base::BindLambdaForTesting([&] {
        return std::vector<EdgeSyncPipeAccess>{personal_pipe, work_pipe};
      }));

  auto* contents = OpenPackagedWelcome(*owner, /*first_run=*/true);
  ASSERT_TRUE(contents);
  ASSERT_TRUE(welcome::IsPackagedWelcomeWindow(*contents));
  ASSERT_EQ("default,work", content::EvalJs(contents, R"(
    magicanWelcome.join.loadWorkspaces().then(rows =>
      rows.filter(row => row.paired).map(row => row.workspaceId).join(','))
  )"));
  const auto binding = [&](std::string_view set) {
    return content::EvalJs(
        contents, content::JsReplace("magicanWelcome.join.readSyncBinding($1, $2)."
                                     "then(value => value.profileId)",
                                     set, set == "personal" ? "default" : "work"));
  };
  const auto code = [&](std::string_view set, std::string_view profile,
                        const sync::SyncKey& key) {
    return content::EvalJs(
        contents,
        content::JsReplace("magicanWelcome.join.submitCode($1, $2, $3)", set,
                           profile, sync::SyncKeyToCode(key)));
  };
  ASSERT_EQ(kWorkSyncProfile, binding("work"));
  work.DropNextNigoriReply();
  EXPECT_EQ(
      "sync_unavailable",
      content::EvalJs(
          contents,
          content::JsReplace("magicanWelcome.join.submitCode('work', $1, "
                             "$2).catch(error => error.code)",
                             kWorkSyncProfile, sync::SyncKeyToCode(work_key))));
  EXPECT_EQ("wrong", code("work", kWorkSyncProfile, personal_key));
  ASSERT_EQ("ok", code("work", kWorkSyncProfile, work_key));

  ASSERT_EQ(kPersonalSyncProfile, binding("personal"));
  EXPECT_EQ("wrong", code("personal", kPersonalSyncProfile, work_key));
  ASSERT_EQ("ok", code("personal", kPersonalSyncProfile, personal_key));
  EXPECT_TRUE(personal.join_posts().empty());
  EXPECT_TRUE(work.join_posts().empty());
  EXPECT_TRUE(
      owner->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).empty());

  // Work has no bookmark choice in this fresh profile. A rotated stamp
  // must still invalidate the explicit verified intent before any write.
  work.ReplaceGrant('c');
  EXPECT_EQ("wrong_code", content::EvalJs(contents, R"(
    magicanWelcome.join.finish(['default', 'work'], {personal: true, work: true})
      .catch(error => error.code)
  )"));
  EXPECT_TRUE(personal.join_posts().empty());
  EXPECT_TRUE(work.join_posts().empty());
  EXPECT_TRUE(
      owner->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).empty());
  {
    base::ScopedAllowBlockingForTesting allow_blocking;
    EXPECT_EQ(welcome::ReadPairedJoinJournal(owner->GetPath()).state,
              welcome::PairedJournalState::kAbsent);
  }
  work.ReplaceGrant('b');

  // The Work write commits first, then loses its reply. Both offer-specific
  // code intents must have reached the durable plan before that write.
  work.DropNextJoinReply();
  EXPECT_EQ("sync_outcome_unknown", content::EvalJs(contents, R"(
    magicanWelcome.join.finish(['default', 'work'], {personal: true, work: true}).catch(error => error.code)
  )"));
  ASSERT_EQ(work.join_posts().size(), 1u);
  EXPECT_TRUE(personal.join_posts().empty());
  base::ScopedAllowBlockingForTesting allow_blocking;
  const auto saved = welcome::ReadPairedJoinJournal(owner->GetPath());
  ASSERT_EQ(saved.state, welcome::PairedJournalState::kPresent);
  const auto plan =
      base::JSONReader::ReadDict(saved.record, base::JSON_PARSE_RFC);
  ASSERT_TRUE(plan);
  const auto* modes = plan->FindDict("set_modes");
  ASSERT_TRUE(modes);
  EXPECT_EQ(modes->FindBool("personal"), true);
  EXPECT_EQ(modes->FindBool("work"), true);
  EXPECT_TRUE(
      owner->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).empty());
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       WelcomeSharesOneCodeAndLocalTargetAcrossWorkspaces) {
  if (!welcome::HasWelcomeAssets()) {
    GTEST_SKIP() << "Packaged Welcome assets are required.";
  }
  Profile* owner = GetProfile();
  const auto key = FixtureSyncKey(1);
  JoinLoopbackHub first("work", "work", kWorkSyncProfile, "first", 'a', key);
  JoinLoopbackHub second("team", "work", kWorkSyncProfile, "second", 'b', key);
  JoinLoopbackHub third("lab", "work", kWorkSyncProfile, "third", 'c', key);
  first.SetRoster(R"([
    {"workspace_id":"work","display_name":"Work","sign_in_set":"work"},
    {"workspace_id":"team","display_name":"Team","sign_in_set":"work"},
    {"workspace_id":"lab","display_name":"Lab","sign_in_set":"work"}
  ])");
  ASSERT_TRUE(first.Start());
  ASSERT_TRUE(second.Start());
  ASSERT_TRUE(third.Start());
  const auto first_pipe = MakeJoinAccess(first, owner->GetPath(), 1);
  const auto second_pipe = MakeJoinAccess(second, owner->GetPath(), 2);
  const auto third_pipe = MakeJoinAccess(third, owner->GetPath(), 3);
  auto roster =
      OverrideLiveSyncPipeAccessesForTesting(base::BindLambdaForTesting([&] {
        return std::vector<EdgeSyncPipeAccess>{first_pipe, second_pipe,
                                               third_pipe};
      }));

  auto* contents = OpenPackagedWelcome(*owner, /*first_run=*/true);
  ASSERT_TRUE(contents);
  ASSERT_TRUE(welcome::IsPackagedWelcomeWindow(*contents));
  ASSERT_EQ("work,team,lab", content::EvalJs(contents, R"(
    magicanWelcome.join.loadWorkspaces().then(rows =>
      rows.filter(row => row.paired).map(row => row.workspaceId).join(','))
  )"));
  ASSERT_EQ(kWorkSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('work', 'work').then(value => value.profileId)
  )"));
  ASSERT_EQ("ok",
            content::EvalJs(
                contents, content::JsReplace(
                              "magicanWelcome.join.submitCode('work', $1, $2)",
                              kWorkSyncProfile, sync::SyncKeyToCode(key))));

  // Work is the primary and sends last. All three writes must have distinct
  // attempts even though there was only one code and one local Work target.
  first.DropNextJoinReply();
  EXPECT_EQ("sync_outcome_unknown", content::EvalJs(contents, R"(
    magicanWelcome.join.finish(['work', 'team', 'lab'], {work: true}).catch(error => error.code)
  )"));
  EXPECT_EQ(first.nigori_reads(), 1);
  EXPECT_EQ(second.nigori_reads(), 0);
  EXPECT_EQ(third.nigori_reads(), 0);
  ASSERT_EQ(first.join_posts().size(), 1u);
  ASSERT_EQ(second.join_posts().size(), 1u);
  ASSERT_EQ(third.join_posts().size(), 1u);
  const auto first_target =
      welcome::ResolvePairedBookmarkTarget(*owner, first.offer(), first_pipe);
  const auto second_target =
      welcome::ResolvePairedBookmarkTarget(*owner, second.offer(), second_pipe);
  const auto third_target =
      welcome::ResolvePairedBookmarkTarget(*owner, third.offer(), third_pipe);
  ASSERT_TRUE(first_target);
  ASSERT_TRUE(second_target);
  ASSERT_TRUE(third_target);
  EXPECT_EQ(first_target->directory, second_target->directory);
  EXPECT_EQ(first_target->directory, third_target->directory);
  EXPECT_NE(first_target->pending, second_target->pending);
  EXPECT_NE(first_target->pending, third_target->pending);

  base::ScopedAllowBlockingForTesting allow_blocking;
  const auto saved = welcome::ReadPairedJoinJournal(owner->GetPath());
  ASSERT_EQ(saved.state, welcome::PairedJournalState::kPresent);
  const auto plan =
      base::JSONReader::ReadDict(saved.record, base::JSON_PARSE_RFC);
  ASSERT_TRUE(plan);
  const auto* modes = plan->FindDict("set_modes");
  ASSERT_TRUE(modes);
  EXPECT_EQ(modes->size(), 1u);
  EXPECT_EQ(modes->FindBool("work"), true);
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       WelcomeUsesOnlyTheSelectedSharedSetWorkspace) {
  if (!welcome::HasWelcomeAssets()) {
    GTEST_SKIP() << "Packaged Welcome assets are required.";
  }
  Profile* owner = GetProfile();
  const auto key = FixtureSyncKey(1);
  JoinLoopbackHub work("work", "work", kWorkSyncProfile, "first", 'a', key);
  JoinLoopbackHub team("team", "work", kWorkSyncProfile, "second", 'b', key);
  work.SetRoster(R"([
    {"workspace_id":"work","display_name":"Work","sign_in_set":"work"},
    {"workspace_id":"team","display_name":"Team","sign_in_set":"work"}
  ])");
  ASSERT_TRUE(work.Start());
  ASSERT_TRUE(team.Start());
  const auto work_pipe = MakeJoinAccess(work, owner->GetPath(), 1);
  const auto team_pipe = MakeJoinAccess(team, owner->GetPath(), 2);
  bool work_available = true;
  auto roster =
      OverrideLiveSyncPipeAccessesForTesting(base::BindLambdaForTesting([&] {
        return work_available
                   ? std::vector<EdgeSyncPipeAccess>{work_pipe, team_pipe}
                   : std::vector<EdgeSyncPipeAccess>{team_pipe};
      }));
  auto* contents = OpenPackagedWelcome(*owner, /*first_run=*/true);
  ASSERT_TRUE(contents);
  ASSERT_EQ("work,team", content::EvalJs(contents, R"(
    magicanWelcome.join.loadWorkspaces().then(rows =>
      rows.filter(row => row.paired).map(row => row.workspaceId).join(','))
  )"));
  // Work appears first and shares the same set. It is unchecked and loses
  // its lease after the picker loads. Team alone owns the code and send.
  work_available = false;
  RetireFixtureLease(work_pipe);
  ASSERT_EQ(kWorkSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('work', 'team')
      .then(value => value.profileId)
  )"));
  ASSERT_EQ("ok",
            content::EvalJs(
                contents, content::JsReplace(
                              "magicanWelcome.join.submitCode('work', $1, $2)",
                              kWorkSyncProfile, sync::SyncKeyToCode(key))));
  team.DropNextJoinReply();
  EXPECT_EQ("sync_outcome_unknown", content::EvalJs(contents, R"(
    magicanWelcome.join.finish(['team'], {work: true})
      .catch(error => error.code)
  )"));
  EXPECT_EQ(0, work.nigori_reads());
  EXPECT_EQ(1, team.nigori_reads());
  EXPECT_TRUE(work.join_posts().empty());
  ASSERT_EQ(1u, team.join_posts().size());
  const auto target =
      welcome::ResolvePairedBookmarkTarget(*owner, team.offer(), team_pipe);
  ASSERT_TRUE(target);
  ASSERT_TRUE(target->pending.FindString("workspace"));
  EXPECT_EQ("team", *target->pending.FindString("workspace"));

  base::ScopedAllowBlockingForTesting allow_blocking;
  const auto saved = welcome::ReadPairedJoinJournal(owner->GetPath());
  ASSERT_EQ(saved.state, welcome::PairedJournalState::kPresent);
  const auto plan =
      base::JSONReader::ReadDict(saved.record, base::JSON_PARSE_RFC);
  ASSERT_TRUE(plan);
  const auto* selection = plan->FindList("selected_workspaces");
  ASSERT_TRUE(selection);
  EXPECT_EQ(*selection, base::ListValue().Append("team"));
  const auto* primary = FindJournalRow(*plan, "team");
  ASSERT_TRUE(primary);
  EXPECT_EQ(primary->FindBool("is_primary"), true);
  EXPECT_FALSE(FindJournalRow(*plan, "work"));
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       WelcomeFreshWorkJoinRetriesTheSameAttempt) {
  if (!welcome::HasWelcomeAssets()) {
    GTEST_SKIP() << "Packaged Welcome assets are required.";
  }
  Profile* owner = GetProfile();
  auto* local_state = g_browser_process->local_state();
  EXPECT_FALSE(local_state->GetDict(prefs::kMagicanWorkspaceProfiles)
                   .contains("owner/work"));

  JoinLoopbackHub hub("work", "work", kWorkSyncProfile, "only", 'b',
                      FixtureSyncKey(2));
  ASSERT_TRUE(hub.Start());
  auto access = MakeJoinAccess(hub, owner->GetPath(), 1);
  auto roster =
      OverrideLiveSyncPipeAccessesForTesting(base::BindLambdaForTesting(
          [&] { return std::vector<EdgeSyncPipeAccess>{access}; }));
  auto* contents = OpenPackagedWelcome(*owner, /*first_run=*/true);
  ASSERT_TRUE(contents);
  ASSERT_TRUE(welcome::IsPackagedWelcomeWindow(*contents));
  ASSERT_EQ(contents->GetLastCommittedURL(), GURL(welcome::kWelcomeUrl));
  ASSERT_EQ(kWorkSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('work', 'work').then(value => value.profileId)
  )"));

  hub.DropNextJoinReply();
  const char kFinish[] = R"(
    magicanWelcome.join.finish(['work'], {work: false}).catch(error => error.code)
  )";
  EXPECT_EQ("sync_outcome_unknown", content::EvalJs(contents, kFinish));
  ASSERT_EQ(hub.join_posts().size(), 1u);
  const auto target =
      welcome::ResolvePairedBookmarkTarget(*owner, hub.offer(), access);
  ASSERT_TRUE(target);
  ASSERT_FALSE(target->personal);
  EXPECT_EQ(target->sync_id, kWorkSyncProfile);
  EXPECT_EQ(target->mapping_key, "owner/work");
  EXPECT_TRUE(
      owner->GetPrefs()->GetDict(sync::kPairedBookmarkJoinPref).empty());
  auto* manager = g_browser_process->profile_manager();
  base::ScopedAllowBlockingForTesting allow_blocking;
  EXPECT_TRUE(welcome::VerifyPairedJoinMapping(
      manager->user_data_dir(), target->mapping_key, target->directory));
  const auto saved = welcome::ReadPairedJoinJournal(owner->GetPath());
  ASSERT_EQ(saved.state, welcome::PairedJournalState::kPresent);

  // Force a retry to stop at receipt lookup, before any local staging or
  // relaunch. The same live document must reach the saved plan again.
  hub.DropNextReceiptReply();
  EXPECT_EQ("sync_outcome_unknown", content::EvalJs(contents, kFinish));
  EXPECT_EQ(hub.receipt_reads(), 1);
  EXPECT_EQ(hub.join_posts().size(), 1u);
  EXPECT_EQ(welcome::ReadPairedJoinJournal(owner->GetPath()).record,
            saved.record);
  const auto reused =
      welcome::ResolvePairedBookmarkTarget(*owner, hub.offer(), access);
  ASSERT_TRUE(reused);
  EXPECT_EQ(reused->directory, target->directory);
  EXPECT_EQ(reused->pending, target->pending);

  const auto work_path = manager->user_data_dir().Append(
      base::FilePath::FromUTF8Unsafe(reused->directory));
  base::test::TestFuture<Profile*> loaded;
  ASSERT_TRUE(manager->LoadProfileByPath(work_path, /*incognito=*/false,
                                         loaded.GetCallback()));
  auto* work_profile = loaded.Get();
  ASSERT_TRUE(work_profile);
  auto* work_prefs = work_profile->GetPrefs();

  // The real staging pref change queues its commit callback. Retire the
  // captured pipe before that callback can continue, with the same Welcome
  // document still open. The journal must survive and the next request must
  // be able to refresh its binding.
  bool retired_during_stage = false;
  PrefChangeRegistrar stage;
  stage.Init(work_prefs);
  stage.Add(sync::kPairedBookmarkJoinPref, base::BindLambdaForTesting([&] {
              if (!retired_during_stage &&
                  !work_prefs->GetDict(sync::kPairedBookmarkJoinPref).empty()) {
                retired_during_stage = true;
                RetireFixtureLease(access);
              }
            }));
  ASSERT_EQ("sync_outcome_unknown", content::EvalJs(contents, kFinish));
  EXPECT_TRUE(retired_during_stage);
  EXPECT_EQ(hub.receipt_reads(), 2);
  EXPECT_EQ(hub.join_posts().size(), 1u);
  EXPECT_EQ(welcome::ReadPairedJoinJournal(owner->GetPath()).record,
            saved.record);
  EXPECT_TRUE(welcome::VerifyPairedJoinPrefs(work_path, reused->sync_id,
                                             reused->pending));
  stage.RemoveAll();

  // Reconnect the original stamped access and recreate the normal transport
  // from staged preferences, as initialization would after relaunch.
  access = MakeJoinAccess(hub, owner->GetPath(), /*generation=*/2);
  MaybeStartEdgeBrowser(*manager);
  ASSERT_TRUE(sync::CreateTransportFactory(*work_profile, "PR44 test"));
  ASSERT_EQ(kWorkSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('work', 'work')
      .then(value => value.profileId)
  )"));

  // The next read belongs to recovery. Retire the lease on the server
  // thread while the subsequent final pre-clear response is in flight.
  // The fixture retirement bit is atomic.
  hub.OnReceiptRead(4, base::BindOnce(&EdgePipeBrowserTest::RetireFixtureLease,
                                      base::Unretained(this), access));
  ASSERT_EQ("sync_outcome_unknown", content::EvalJs(contents, kFinish));
  EXPECT_EQ(hub.receipt_reads(), 4);
  EXPECT_EQ(welcome::ReadPairedJoinJournal(owner->GetPath()).record,
            saved.record);
  EXPECT_EQ(work_prefs->GetDict(sync::kPairedBookmarkJoinPref),
            reused->pending);

  access = MakeJoinAccess(hub, owner->GetPath(), /*generation=*/3);
  sync::RoutesFor(*work_profile)->Refresh();
  ASSERT_EQ(kWorkSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('work', 'work').then(value => value.profileId)
  )"));
  EXPECT_EQ("applied", content::EvalJs(contents, kFinish));
  EXPECT_EQ(hub.join_posts().size(), 1u);
  EXPECT_GE(hub.receipt_reads(), 6);
  EXPECT_EQ(hub.nigori_reads(), 0);
  EXPECT_EQ(welcome::ReadPairedJoinJournal(owner->GetPath()).state,
            welcome::PairedJournalState::kCompleted);
  EXPECT_EQ(welcome::ReadPairedJoinJournal(owner->GetPath()).record, saved.record);
  EXPECT_FALSE(owner->GetPrefs()->GetBoolean(sync::kResumePairedJoinPlanPref));
  EXPECT_TRUE(
      work_prefs->GetDict(sync::kCompletedPairedBookmarkJoinPref).empty());
}

IN_PROC_BROWSER_TEST_F(
    EdgePipeBrowserTest,
    WelcomeVerifiedFinalizationRetainsAttemptAfterRouteLoss) {
  if (!welcome::HasWelcomeAssets()) {
    GTEST_SKIP() << "Packaged Welcome assets are required.";
  }
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedTempDir credentials;
  ASSERT_TRUE(credentials.CreateUniqueTempDir());
  JoinTestKeychain keychain;
  ASSERT_TRUE(
      keychain.Create(credentials.GetPath().AppendASCII("test.keychain")));

  Profile* owner = GetProfile();
  const auto key = FixtureSyncKey(1);
  JoinLoopbackHub hub("default", "personal", kPersonalSyncProfile, "one", 'a',
                      key);
  JoinLoopbackHub other("work", "work", kWorkSyncProfile, "two", 'b',
                        FixtureSyncKey(2));
  ASSERT_TRUE(hub.Start());
  ASSERT_TRUE(other.Start());
  auto access = MakeJoinAccess(hub, owner->GetPath(), 1);
  const auto other_access = MakeJoinAccess(other, owner->GetPath(), 2);
  auto roster =
      OverrideLiveSyncPipeAccessesForTesting(base::BindLambdaForTesting([&] {
        if (access.lease->IsLive()) {
          return std::vector<EdgeSyncPipeAccess>{access, other_access};
        }
        return std::vector<EdgeSyncPipeAccess>{other_access};
      }));
  auto* contents = OpenPackagedWelcome(*owner, /*first_run=*/true);
  ASSERT_TRUE(contents);
  const auto bind = [&] {
    return content::EvalJs(contents, R"(
      magicanWelcome.join.readSyncBinding('personal', 'default')
        .then(value => value.profileId)
    )");
  };
  const auto verify = [&] {
    return content::EvalJs(
        contents,
        content::JsReplace("magicanWelcome.join.submitCode('personal', $1, $2)",
                           kPersonalSyncProfile, sync::SyncKeyToCode(key)));
  };
  const char kFinish[] = R"(
    magicanWelcome.join.finish(['default'], {personal: true})
      .catch(error => error.code)
  )";
  ASSERT_EQ(kPersonalSyncProfile, bind());
  ASSERT_EQ("ok", verify());
  hub.DropNextJoinReply();
  ASSERT_EQ("sync_outcome_unknown", content::EvalJs(contents, kFinish));
  ASSERT_EQ(1u, hub.join_posts().size());

  const auto saved = welcome::ReadPairedJoinJournal(owner->GetPath());
  ASSERT_EQ(welcome::PairedJournalState::kPresent, saved.state);
  const auto plan =
      base::JSONReader::ReadDict(saved.record, base::JSON_PARSE_RFC);
  ASSERT_TRUE(plan);
  const auto* row = FindJournalRow(*plan, "default");
  ASSERT_TRUE(row);
  const auto* id = row->FindString("attempt_id");
  ASSERT_TRUE(id);

  const auto target =
      welcome::ResolvePairedBookmarkTarget(*owner, hub.offer(), access);
  ASSERT_TRUE(target);
  auto* local = g_browser_process->local_state();
  auto mappings = local->GetDict(prefs::kMagicanWorkspaceProfiles).Clone();
  mappings.Set(target->mapping_key, target->directory);
  local->SetDict(prefs::kMagicanWorkspaceProfiles, std::move(mappings));
  auto* prefs = owner->GetPrefs();
  prefs->SetDict(sync::kPairedBookmarkJoinPref, target->pending.Clone());
  prefs->SetDict(sync::kSyncPipeScopePref, target->pending.Clone());
  prefs->SetString(sync::kSyncProfileIdPref, target->sync_id);
  prefs->SetString(sync::kSyncRoutePref, sync::kRoutePipe);
  prefs->SetBoolean("sync.enable_local_sync_backend", true);
  // Model the startup route that loads an already staged profile. Seed a
  // real, attempt-bound bookmark witness without an external sync engine.
  MaybeStartEdgeBrowser(*g_browser_process->profile_manager());
  ASSERT_TRUE(sync::CreateTransportFactory(*owner, "PR44 test"));
  ASSERT_NO_FATAL_FAILURE(SeedBookmarkJoinWitness(*owner, *id));

  std::atomic_int before_rename{0};
  const auto captured = access;
  auto completion = welcome::OverrideBeforeJoinCompletionForTesting(
      base::BindLambdaForTesting([this, captured, &before_rename] {
        before_rename.fetch_add(1);
        RetireFixtureLease(captured);
      }));
  ASSERT_EQ("sync_outcome_unknown", content::EvalJs(contents, kFinish));
  EXPECT_EQ(1, before_rename.load());
  const auto archived = welcome::ReadPairedJoinJournal(owner->GetPath());
  ASSERT_EQ(welcome::PairedJournalState::kCompleted, archived.state);
  EXPECT_EQ(saved.record, archived.record);
  EXPECT_TRUE(prefs->GetBoolean(sync::kResumePairedJoinPlanPref));
  EXPECT_TRUE(prefs->GetDict(sync::kPairedBookmarkJoinPref).empty());
  EXPECT_TRUE(welcome::VerifyCompletedPairedJoinPrefs(
      owner->GetPath(), target->sync_id, target->pending, *id));
  EXPECT_EQ(1u, hub.join_posts().size());
  completion.RunAndReset();

  // A different current, live Workspace is individually valid, but cannot
  // replace the unconfirmed earlier completion. Drop any mistaken new write's
  // reply so a regression cannot trigger a browser relaunch.
  other.DropNextJoinReply();
  ASSERT_EQ(kWorkSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('work', 'work')
      .then(value => value.profileId)
  )"));
  EXPECT_EQ("sync_outcome_unknown", content::EvalJs(contents, R"(
    magicanWelcome.join.finish(['work'], {work: false}).catch(error => error.code)
  )"));
  EXPECT_TRUE(other.join_posts().empty());
  EXPECT_EQ(1u, hub.join_posts().size());
  EXPECT_TRUE(prefs->GetBoolean(sync::kResumePairedJoinPlanPref));
  const auto still_unconfirmed =
      welcome::ReadPairedJoinJournal(owner->GetPath());
  ASSERT_EQ(welcome::PairedJournalState::kCompleted, still_unconfirmed.state);
  EXPECT_EQ(saved.record, still_unconfirmed.record);

  access = MakeJoinAccess(hub, owner->GetPath(), /*generation=*/3);
  sync::RoutesFor(*owner)->Refresh();
  ASSERT_EQ(kPersonalSyncProfile, bind());
  ASSERT_EQ("ok", verify());
  EXPECT_EQ("applied", content::EvalJs(contents, kFinish));
  EXPECT_EQ(1u, hub.join_posts().size());
  EXPECT_FALSE(prefs->GetBoolean(sync::kResumePairedJoinPlanPref));
  const auto confirmed = welcome::ReadPairedJoinJournal(owner->GetPath());
  EXPECT_EQ(welcome::PairedJournalState::kCompleted, confirmed.state);
  EXPECT_EQ(saved.record, confirmed.record);
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       WelcomeInvalidationBeforeCompletionKeepsJournalPending) {
  if (!welcome::HasWelcomeAssets())
    GTEST_SKIP() << "Packaged Welcome assets are required.";
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedAllowBaseSyncPrimitivesForTesting allow_wait;
  base::ScopedTempDir credentials;
  ASSERT_TRUE(credentials.CreateUniqueTempDir());
  JoinTestKeychain keychain;
  ASSERT_TRUE(keychain.Create(credentials.GetPath().AppendASCII("test.keychain")));
  Profile* owner = GetProfile();
  const auto key = FixtureSyncKey(1);
  JoinLoopbackHub hub("default", "personal", kPersonalSyncProfile, "one", 'a', key);
  ASSERT_TRUE(hub.Start());
  auto access = MakeJoinAccess(hub, owner->GetPath(), 1);
  auto roster = OverrideLiveSyncPipeAccessesForTesting(
      base::BindLambdaForTesting([&] { return std::vector<EdgeSyncPipeAccess>{access}; }));
  auto* contents = OpenPackagedWelcome(*owner, /*first_run=*/true);
  ASSERT_TRUE(contents);
  ASSERT_EQ(kPersonalSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('personal', 'default').then(value => value.profileId)
  )"));
  ASSERT_EQ("ok", content::EvalJs(contents, content::JsReplace(
      "magicanWelcome.join.submitCode('personal', $1, $2)",
      kPersonalSyncProfile, sync::SyncKeyToCode(key))));
  const char kFinish[] = R"(
    magicanWelcome.join.finish(['default'], {personal: true}).catch(error => error.code)
  )";
  hub.DropNextJoinReply();
  ASSERT_EQ("sync_outcome_unknown", content::EvalJs(contents, kFinish));
  const auto saved = welcome::ReadPairedJoinJournal(owner->GetPath());
  ASSERT_EQ(welcome::PairedJournalState::kPresent, saved.state);
  const auto plan = base::JSONReader::ReadDict(saved.record, base::JSON_PARSE_RFC);
  ASSERT_TRUE(plan);
  const auto* row = FindJournalRow(*plan, "default");
  const auto* id = row ? row->FindString("attempt_id") : nullptr;
  ASSERT_TRUE(id);
  const auto target = welcome::ResolvePairedBookmarkTarget(*owner, hub.offer(), access);
  ASSERT_TRUE(target);
  auto* local = g_browser_process->local_state();
  auto mappings = local->GetDict(prefs::kMagicanWorkspaceProfiles).Clone();
  mappings.Set(target->mapping_key, target->directory);
  local->SetDict(prefs::kMagicanWorkspaceProfiles, std::move(mappings));
  auto* prefs = owner->GetPrefs();
  prefs->SetDict(sync::kPairedBookmarkJoinPref, target->pending.Clone());
  prefs->SetDict(sync::kSyncPipeScopePref, target->pending.Clone());
  prefs->SetString(sync::kSyncProfileIdPref, target->sync_id);
  prefs->SetString(sync::kSyncRoutePref, sync::kRoutePipe);
  prefs->SetBoolean("sync.enable_local_sync_backend", true);
  MaybeStartEdgeBrowser(*g_browser_process->profile_manager());
  ASSERT_TRUE(sync::CreateTransportFactory(*owner, "PR44 selection fence"));
  ASSERT_NO_FATAL_FAILURE(SeedBookmarkJoinWitness(*owner, *id));
  auto ui = base::SequencedTaskRunner::GetCurrentDefault();
  auto switched = base::MakeRefCounted<base::RefCountedData<std::atomic<bool>>>(
      std::in_place, false);
  auto owner_weak = owner->GetWeakPtr();
  auto completion = welcome::OverrideBeforeJoinCompletionForTesting(
      base::BindLambdaForTesting([ui, owner_weak, switched] {
        auto done = base::MakeRefCounted<base::RefCountedData<base::WaitableEvent>>();
        if (ui->PostTask(FROM_HERE, base::BindOnce(
                [](base::WeakPtr<Profile> owner,
                   scoped_refptr<base::RefCountedData<base::WaitableEvent>> done,
                   scoped_refptr<base::RefCountedData<std::atomic<bool>>> switched) {
                  if (owner) {
                    InvalidateSelectedInstallation(*owner);
                    switched->data.store(true);
                  }
                  done->data.Signal();
                }, owner_weak, done, switched)))
          done->data.TimedWait(base::Seconds(5));
      }));
  EXPECT_EQ("sync_outcome_unknown", content::EvalJs(contents, kFinish));
  EXPECT_TRUE(switched->data.load());
  const auto after = welcome::ReadPairedJoinJournal(owner->GetPath());
  EXPECT_EQ(welcome::PairedJournalState::kPresent, after.state);
  EXPECT_EQ(saved.record, after.record);
  EXPECT_EQ(1u, hub.join_posts().size());
  EXPECT_TRUE(prefs->GetBoolean(sync::kResumePairedJoinPlanPref));
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       WelcomeRecoveryIsScopedToTheSelectedPairing) {
  if (!welcome::HasWelcomeAssets()) {
    GTEST_SKIP() << "Packaged Welcome assets are required.";
  }
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedAllowBaseSyncPrimitivesForTesting allow_transport_wait;
  Profile* owner = GetProfile();
  JoinLoopbackHub old("default", "personal", kPersonalSyncProfile, "one", 'a',
                      FixtureSyncKey(1));
  JoinLoopbackHub colliding("default", "personal", kPersonalSyncProfile,
                            "foreign", 'b', FixtureSyncKey(2));
  JoinLoopbackHub remaining("work", "work", kWorkSyncProfile, "new", 'c',
                            FixtureSyncKey(3));
  remaining.SetRoster(R"([
    {"workspace_id":"work","display_name":"Work","sign_in_set":"work"}
  ])");
  ASSERT_TRUE(old.Start());
  ASSERT_TRUE(colliding.Start());
  ASSERT_TRUE(remaining.Start());
  const auto old_access = MakeJoinAccess(old, owner->GetPath(), 1);
  auto foreign_access = MakeJoinAccess(colliding, owner->GetPath(), 2);
  const auto remaining_access = MakeJoinAccess(remaining, owner->GetPath(), 3);

  owner->GetPrefs()->SetBoolean(sync::kResumePairedJoinPlanPref, true);
  base::RunLoop flushed;
  owner->GetPrefs()->CommitPendingWrite(flushed.QuitClosure());
  flushed.Run();
  std::string journal;
  ASSERT_EQ(
      welcome::PairedJoinOutcome::kJoined,
      welcome::JoinPairedMemberships(
          {}, base::ListValue().Append("default"), old_access, old.offer(),
          false, base::DictValue().Set("personal", false), base::DictValue(),
          base::MakeRefCounted<welcome::PairedJoinAttempt>(), &journal));
  ASSERT_TRUE(welcome::CompletePairedJoinJournal(owner->GetPath(), journal));
  owner->GetPrefs()->ClearPref(sync::kResumePairedJoinPlanPref);

  // The colliding route uses the same device, peer, server and Workspace
  // labels as the saved record. The authenticated principal and hub remain
  // independent scope checks.
  foreign_access.principal = "another-principal";
  auto selected = foreign_access;
  std::optional<EdgeSyncPipeAccess> additional;
  auto roster =
      OverrideLiveSyncPipeAccessesForTesting(base::BindLambdaForTesting(
          [&] {
            std::vector<EdgeSyncPipeAccess> result{selected};
            if (additional)
              result.push_back(*additional);
            return result;
          }));
  auto* contents = OpenPackagedWelcome(*owner, /*first_run=*/true);
  ASSERT_TRUE(contents);
  const auto paired = [&] {
    return content::EvalJs(contents, R"(
      magicanWelcome.join.loadWorkspaces().then(rows =>
        rows.filter(row => row.paired).map(row => row.workspaceId).join(','))
    )");
  };
  ASSERT_EQ("default", paired());
  EXPECT_EQ(base::Value(),
            content::EvalJs(contents, "magicanWelcome.join.readRecovery()"));

  selected.principal = old_access.principal;
  selected.engine_origin = GURL("https://different-hub.example/");
  ASSERT_EQ("default", paired());
  EXPECT_EQ(base::Value(),
            content::EvalJs(contents, "magicanWelcome.join.readRecovery()"));

  // A newly installed engine at the same URL and principal must not see the
  // old completion, even when every public Workspace label collides.
  selected = foreign_access;
  selected.principal = old_access.principal;
  selected.engine_origin = old_access.engine_origin;
  selected.lease = MakeFixtureLease(
      colliding.origin(), iroh::PipeTarget{.server_id = "replacement-server",
                                            .peer_node_id = "fixture-peer"}, 4);
  ASSERT_EQ("default", paired());
  EXPECT_EQ(base::Value(),
            content::EvalJs(contents, "magicanWelcome.join.readRecovery()"));
  EXPECT_EQ(journal, welcome::ReadPairedJoinJournal(owner->GetPath()).record);
  owner->GetPrefs()->SetBoolean(sync::kResumePairedJoinPlanPref, true);
  EXPECT_EQ("sync_outcome_unknown", content::EvalJs(contents, R"(
    magicanWelcome.join.readRecovery().catch(error => error.code)
  )"));
  EXPECT_EQ(journal, welcome::ReadPairedJoinJournal(owner->GetPath()).record);
  owner->GetPrefs()->ClearPref(sync::kResumePairedJoinPlanPref);

  // The current installation's roster must not mark another installation's
  // live Work pipe as paired or use it for the code binding.
  old.SetRoster(R"([
    {"workspace_id":"default","display_name":"Personal","sign_in_set":"personal"},
    {"workspace_id":"work","display_name":"Work","sign_in_set":"work"}
  ])");
  selected = old_access;
  auto other_installation = remaining_access;
  other_installation.lease = MakeFixtureLease(
      remaining.origin(), iroh::PipeTarget{.server_id = "replacement-server",
                                            .peer_node_id = "fixture-peer"}, 5);
  additional = other_installation;
  ASSERT_EQ("default", paired());
  EXPECT_EQ("sync_unavailable", content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('work', 'work').catch(error => error.code)
  )"));
  EXPECT_EQ(journal, welcome::ReadPairedJoinJournal(owner->GetPath()).record);
  additional.reset();

  // On the original pairing the old Workspace is gone. The confirmed plan
  // remains historical and can still be displayed beside the current roster.
  selected = remaining_access;
  ASSERT_EQ("work", paired());
  EXPECT_EQ("default|true|true", content::EvalJs(contents, R"(
    magicanWelcome.join.readRecovery().then(plan =>
      [plan.workspaceIds.join(','), plan.completed, plan.confirmed].join('|'))
  )"));
  const auto saved = welcome::ReadPairedJoinJournal(owner->GetPath());
  ASSERT_EQ(welcome::PairedJournalState::kCompleted, saved.state);
  EXPECT_EQ(journal, saved.record);
  EXPECT_EQ(1u, old.join_posts().size());
  EXPECT_TRUE(colliding.join_posts().empty());
  EXPECT_TRUE(remaining.join_posts().empty());
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       WelcomeRejectsCachedRosterAfterInstallationSwitch) {
  if (!welcome::HasWelcomeAssets())
    GTEST_SKIP() << "Packaged Welcome assets are required.";
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedAllowBaseSyncPrimitivesForTesting allow_transport_wait;
  Profile* owner = GetProfile();
  JoinLoopbackHub first("default", "personal", kPersonalSyncProfile, "one",
                        'a', FixtureSyncKey(1));
  JoinLoopbackHub second("default", "personal", kPersonalSyncProfile, "two",
                         'b', FixtureSyncKey(2));
  ASSERT_TRUE(first.Start());
  ASSERT_TRUE(second.Start());
  auto a = MakeJoinAccess(first, owner->GetPath(), 1);
  auto b = MakeJoinAccess(second, owner->GetPath(), 2);
  b.principal = a.principal;
  b.engine_origin = a.engine_origin;
  b.lease = MakeFixtureLease(second.origin(),
      iroh::PipeTarget{.server_id = "replacement-server",
                       .peer_node_id = "fixture-peer"}, 3);
  auto selected = a;
  auto roster = OverrideLiveSyncPipeAccessesForTesting(
      base::BindLambdaForTesting([&] {
        return std::vector<EdgeSyncPipeAccess>{selected, a};
      }));
  auto* contents = OpenPackagedWelcome(*owner, /*first_run=*/true);
  ASSERT_TRUE(contents);
  ASSERT_EQ("default", content::EvalJs(contents, R"(
    magicanWelcome.join.loadWorkspaces().then(rows =>
      rows.filter(row => row.paired).map(row => row.workspaceId).join(','))
  )"));
  ASSERT_EQ(kPersonalSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('personal', 'default')
      .then(value => value.profileId)
  )"));
  selected = b;
  EXPECT_EQ("sync_unavailable", content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('personal', 'default').catch(error => error.code)
  )"));
  EXPECT_EQ("sync_unavailable", content::EvalJs(contents, R"(
    magicanWelcome.join.finish(['default'], {personal: false}).catch(error => error.code)
  )"));
  EXPECT_TRUE(first.join_posts().empty());
  EXPECT_TRUE(second.join_posts().empty());
  ASSERT_EQ("default", content::EvalJs(contents, R"(
    magicanWelcome.join.loadWorkspaces().then(rows =>
      rows.filter(row => row.paired).map(row => row.workspaceId).join(','))
  )"));
  EXPECT_EQ(kPersonalSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('personal', 'default')
      .then(value => value.profileId)
  )"));
  EXPECT_TRUE(first.join_posts().empty());
  EXPECT_TRUE(second.join_posts().empty());
  second.DropNextJoinReply();
  EXPECT_EQ("sync_outcome_unknown", content::EvalJs(contents, R"(
    magicanWelcome.join.finish(['default'], {personal: false}).catch(error => error.code)
  )"));
  EXPECT_TRUE(first.join_posts().empty());
  EXPECT_EQ(1u, second.join_posts().size());
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       ConfirmationAdmissionRejectsSelectedInstallationChange) {
  JoinLoopbackHub first("default", "personal", kPersonalSyncProfile, "one",
                        'a', FixtureSyncKey(1));
  JoinLoopbackHub second("default", "personal", kPersonalSyncProfile, "two",
                         'b', FixtureSyncKey(2));
  ASSERT_TRUE(first.Start());
  ASSERT_TRUE(second.Start());
  auto a = MakeJoinAccess(first, GetProfile()->GetPath(), 1);
  auto b = MakeJoinAccess(second, GetProfile()->GetPath(), 2);
  b.lease = MakeFixtureLease(second.origin(),
      iroh::PipeTarget{.server_id = "replacement-server",
                       .peer_node_id = "fixture-peer"}, 3);
  auto selected = a;
  auto runner = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  auto attempt = base::MakeRefCounted<welcome::PairedJoinAttempt>();
  attempt->SetAdmissionGuard(runner, base::BindLambdaForTesting([&] {
    return selected.lease->server_id() == a.lease->server_id();
  }));
  auto offered = first.offer();
  std::optional<base::DictValue> result;
  std::thread worker([&] {
    base::ScopedAllowBlockingForTesting allow_blocking;
    base::ScopedAllowBaseSyncPrimitivesForTesting allow_wait;
    result = welcome::FetchPairedSyncOfferGuarded(a, std::move(offered), attempt);
  });
  for (int i = 0; i < 500 && !runner->HasPendingTask(); ++i)
    base::PlatformThread::Sleep(base::Milliseconds(1));
  const bool was_queued = runner->HasPendingTask();
  selected = b;  // The first Workspace lease remains live.
  runner->RunUntilIdle();
  worker.join();
  EXPECT_TRUE(was_queued);
  EXPECT_FALSE(result);
  EXPECT_TRUE(attempt->retired());
  EXPECT_EQ(0, first.confirmation_posts());
  EXPECT_EQ(0, second.confirmation_posts());
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       WelcomeConfirmationRejectsLateInstallationSwitch) {
  if (!welcome::HasWelcomeAssets())
    GTEST_SKIP() << "Packaged Welcome assets are required.";
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedTempDir settings_dir;
  ASSERT_TRUE(settings_dir.CreateUniqueTempDir());
  const auto config = settings_dir.GetPath().AppendASCII("magician.toml");
  constexpr char kA[] = "[network]\nengine_base_url = 'https://engine.example'\n";
  constexpr char kB[] = "[network]\nengine_base_url = 'https://replacement.example'\n";
  {
    base::AutoLock lock(settings::SettingsWriteLock());
    ASSERT_TRUE(settings::WriteConfigFile(config, kA));
  }
  JoinLoopbackHub first("default", "personal", kPersonalSyncProfile, "one",
                        'a', FixtureSyncKey(1));
  JoinLoopbackHub second("default", "personal", kPersonalSyncProfile, "two",
                         'b', FixtureSyncKey(2));
  first.SetConfirmed(false);
  ASSERT_TRUE(first.Start());
  ASSERT_TRUE(second.Start());
  auto a = MakeJoinAccess(first, GetProfile()->GetPath(), 1);
  auto b = MakeJoinAccess(second, GetProfile()->GetPath(), 2);
  b.lease = MakeFixtureLease(second.origin(),
      iroh::PipeTarget{.server_id = "replacement-server",
                       .peer_node_id = "fixture-peer"}, 3);
  auto selected = a;
  bool switch_on_admission = false;
  bool committed_round_trip = false;
  int selection_reads = 0;
  auto roster = OverrideLiveSyncPipeAccessesForTesting(
      base::BindLambdaForTesting([&] {
        // Initial confirmation checks selected and live routes. The next
        // selected read is the queued worker's UI admission callback.
        if (switch_on_admission && ++selection_reads == 3) {
          selected = b;
          base::AutoLock lock(settings::SettingsWriteLock());
          const bool wrote_b = settings::WriteConfigFile(config, kB);
          const bool wrote_a = settings::WriteConfigFile(config, kA);
          committed_round_trip = wrote_b && wrote_a;
          selected = a;
        }
        return std::vector<EdgeSyncPipeAccess>{selected, a};
      }));
  auto* contents = OpenPackagedWelcome(*GetProfile(), /*first_run=*/true);
  ASSERT_TRUE(contents);
  ASSERT_EQ("owner-confirmation-required", content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('personal', 'default').then(binding => {
      window.pendingBinding = binding; return binding.state;
    })
  )"));
  switch_on_admission = true;
  EXPECT_EQ("sync_unavailable", content::EvalJs(contents, R"(
    magicanWelcome.join.confirmSyncBinding(window.pendingBinding)
      .catch(error => error.code)
  )"));
  EXPECT_GE(selection_reads, 3);
  EXPECT_TRUE(committed_round_trip);
  EXPECT_EQ(0, first.confirmation_posts());
  EXPECT_EQ(0, second.confirmation_posts());
  switch_on_admission = false;
  ASSERT_EQ("owner-confirmation-required", content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('personal', 'default').then(binding => {
      window.pendingBinding = binding; return binding.state;
    })
  )"));
  EXPECT_EQ("bound", content::EvalJs(contents, R"(
    magicanWelcome.join.confirmSyncBinding(window.pendingBinding)
      .then(binding => binding.state)
  )"));
  EXPECT_EQ(1, first.confirmation_posts());
  EXPECT_EQ(0, second.confirmation_posts());
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       WelcomeFinishRejectsInstallationRoundTrip) {
  if (!welcome::HasWelcomeAssets())
    GTEST_SKIP() << "Packaged Welcome assets are required.";
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedAllowBaseSyncPrimitivesForTesting allow_wait;
  base::ScopedTempDir credentials;
  ASSERT_TRUE(credentials.CreateUniqueTempDir());
  JoinTestKeychain keychain;
  ASSERT_TRUE(keychain.Create(credentials.GetPath().AppendASCII("test.keychain")));
  ASSERT_TRUE(credential::StoreGenericPassword(
      credential::kEngineSessionService, "pr44-fixture", "session-a", false));
  Profile* owner = GetProfile();
  JoinLoopbackHub first("default", "personal", kPersonalSyncProfile, "one",
                        'a', FixtureSyncKey(1));
  JoinLoopbackHub second("default", "personal", kPersonalSyncProfile, "two",
                         'b', FixtureSyncKey(2));
  ASSERT_TRUE(first.Start());
  ASSERT_TRUE(second.Start());
  auto a = MakeJoinAccess(first, owner->GetPath(), 1);
  auto b = MakeJoinAccess(second, owner->GetPath(), 2);
  b.lease = MakeFixtureLease(second.origin(),
      iroh::PipeTarget{.server_id = "replacement-server",
                       .peer_node_id = "fixture-peer"}, 3);
  auto selected = a;
  bool switch_when_published = false;
  bool switched = false;
  bool committed_round_trip = false;
  std::string published;
  auto roster = OverrideLiveSyncPipeAccessesForTesting(
      base::BindLambdaForTesting([&] {
        if (switch_when_published && !switched) {
          const auto saved = welcome::ReadPairedJoinJournal(owner->GetPath());
          if (saved.state == welcome::PairedJournalState::kPresent) {
            switched = true;
            published = saved.record;
            selected = b;
            const bool wrote_b = credential::StoreGenericPassword(
                credential::kEngineSessionService, "pr44-fixture", "session-b", false);
            const bool wrote_a = credential::StoreGenericPassword(
                credential::kEngineSessionService, "pr44-fixture", "session-a", false);
            committed_round_trip = wrote_b && wrote_a;
            selected = a;
          }
        }
        return std::vector<EdgeSyncPipeAccess>{selected, a};
      }));
  auto* contents = OpenPackagedWelcome(*owner, /*first_run=*/true);
  ASSERT_TRUE(contents);
  ASSERT_EQ(kPersonalSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('personal', 'default')
      .then(binding => binding.profileId)
  )"));
  switch_when_published = true;
  EXPECT_EQ("sync_outcome_unknown", content::EvalJs(contents, R"(
    magicanWelcome.join.finish(['default'], {personal: false}).catch(error => error.code)
  )"));
  EXPECT_TRUE(switched);
  EXPECT_TRUE(committed_round_trip);
  ASSERT_FALSE(published.empty());
  EXPECT_EQ(published, welcome::ReadPairedJoinJournal(owner->GetPath()).record);
  EXPECT_TRUE(first.join_posts().empty());
  EXPECT_TRUE(second.join_posts().empty());
  switch_when_published = false;
  ASSERT_EQ(kPersonalSyncProfile, content::EvalJs(contents, R"(
    magicanWelcome.join.readSyncBinding('personal', 'default')
      .then(binding => binding.profileId)
  )"));
  first.DropNextJoinReply();
  EXPECT_EQ("sync_outcome_unknown", content::EvalJs(contents, R"(
    magicanWelcome.join.finish(['default'], {personal: false}).catch(error => error.code)
  )"));
  EXPECT_EQ(1u, first.join_posts().size());
  EXPECT_TRUE(second.join_posts().empty());
  EXPECT_EQ(published, welcome::ReadPairedJoinJournal(owner->GetPath()).record);
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       WithheldJoinAdmissionKeepsPublishedJournal) {
  base::ScopedAllowBlockingForTesting allow_blocking;
  Profile* owner = GetProfile();
  owner->GetPrefs()->SetBoolean(sync::kResumePairedJoinPlanPref, true);
  base::RunLoop flushed;
  owner->GetPrefs()->CommitPendingWrite(flushed.QuitClosure());
  flushed.Run();
  JoinLoopbackHub hub("default", "personal", kPersonalSyncProfile, "one",
                      'a', FixtureSyncKey(1));
  ASSERT_TRUE(hub.Start());
  auto pipe = MakeJoinAccess(hub, owner->GetPath(), 1);
  auto offer = hub.offer();
  auto runner = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  auto attempt = base::MakeRefCounted<welcome::PairedJoinAttempt>();
  attempt->SetAdmissionGuard(runner, base::BindRepeating([] { return true; }));
  std::string journal;
  auto outcome = welcome::PairedJoinOutcome::kNotSent;
  const auto path = owner->GetPath();
  std::thread worker([&] {
    base::ScopedAllowBlockingForTesting allow_worker_blocking;
    base::ScopedAllowBaseSyncPrimitivesForTesting allow_wait;
    outcome = welcome::JoinPairedMemberships(
        {}, base::ListValue().Append("default"), pipe, offer, false,
        base::DictValue().Set("personal", false), base::DictValue(), attempt,
        &journal);
  });
  worker.join();
  EXPECT_EQ(welcome::PairedJoinOutcome::kMayHaveWritten, outcome);
  ASSERT_FALSE(journal.empty());
  EXPECT_EQ(journal, welcome::ReadPairedJoinJournal(path).record);
  EXPECT_TRUE(hub.join_posts().empty());
  EXPECT_TRUE(runner->HasPendingTask());
  runner->RunUntilIdle();
  EXPECT_TRUE(hub.join_posts().empty());
  EXPECT_EQ(journal, welcome::ReadPairedJoinJournal(path).record);
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       ExpiredAdmissionCannotWinBeforeWorkerRecordsTimeout) {
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedAllowBaseSyncPrimitivesForTesting allow_wait;
  Profile* owner = GetProfile();
  owner->GetPrefs()->SetBoolean(sync::kResumePairedJoinPlanPref, true);
  base::RunLoop flushed;
  owner->GetPrefs()->CommitPendingWrite(flushed.QuitClosure());
  flushed.Run();
  JoinLoopbackHub hub("default", "personal", kPersonalSyncProfile, "one",
                      'a', FixtureSyncKey(1));
  ASSERT_TRUE(hub.Start());
  auto pipe = MakeJoinAccess(hub, owner->GetPath(), 1);
  auto offer = hub.offer();
  auto runner = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  auto attempt = base::MakeRefCounted<welcome::PairedJoinAttempt>();
  attempt->SetAdmissionGuard(runner, base::BindRepeating([] { return true; }));
  std::atomic<bool> clock_expired{false};
  const base::TimeTicks start = base::TimeTicks::Now();
  base::WaitableEvent worker_waited;
  base::WaitableEvent release_worker;
  attempt->SetAdmissionClockForTesting(
      base::BindLambdaForTesting([&] {
        return start + (clock_expired.load() ? base::Seconds(2)
                                              : base::TimeDelta());
      }),
      base::BindLambdaForTesting([&] {
        worker_waited.Signal();
        release_worker.Wait();
      }));
  std::string journal;
  auto outcome = welcome::PairedJoinOutcome::kNotSent;
  const auto path = owner->GetPath();
  std::thread worker([&] {
    base::ScopedAllowBlockingForTesting allow_worker_blocking;
    base::ScopedAllowBaseSyncPrimitivesForTesting allow_worker_wait;
    outcome = welcome::JoinPairedMemberships(
        {}, base::ListValue().Append("default"), pipe, offer, false,
        base::DictValue().Set("personal", false), base::DictValue(), attempt,
        &journal);
  });
  const bool paused = worker_waited.TimedWait(base::Seconds(5));
  if (paused) {
    clock_expired.store(true);
    runner->RunUntilIdle();
  }
  release_worker.Signal();
  worker.join();
  EXPECT_TRUE(paused);
  EXPECT_EQ(welcome::PairedJoinOutcome::kMayHaveWritten, outcome);
  ASSERT_FALSE(journal.empty());
  EXPECT_EQ(journal, welcome::ReadPairedJoinJournal(path).record);
  EXPECT_TRUE(hub.join_posts().empty());
  EXPECT_TRUE(attempt->retired());
  EXPECT_FALSE(attempt->may_have_written());
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       PairedJoinResolvesOnlyTheDedicatedMappedProfile) {
  Profile* owner = GetProfile();
  auto* manager = g_browser_process->profile_manager();
  auto* local_state = g_browser_process->local_state();
  const auto owner_directory = owner->GetPath().BaseName().AsUTF8Unsafe();
  const auto dedicated_path = manager->GenerateNextProfileDirectoryPath();
  const auto dedicated_directory = dedicated_path.BaseName().AsUTF8Unsafe();

  JoinLoopbackHub first("work", "work", kWorkSyncProfile, "first", 'a',
                        FixtureSyncKey(1));
  JoinLoopbackHub second("lab", "work", kWorkSyncProfile, "second", 'b',
                         FixtureSyncKey(1));
  ASSERT_TRUE(first.Start());
  ASSERT_TRUE(second.Start());
  const auto first_pipe = MakeJoinAccess(first, owner->GetPath(), 1);
  const auto second_pipe = MakeJoinAccess(second, owner->GetPath(), 2);
  const auto first_offer = first.offer();
  const auto second_offer = second.offer();
  EXPECT_FALSE(
      welcome::ResolvePairedBookmarkTarget(*owner, first_offer, first_pipe));

  profiles::testing::CreateProfileSync(manager, dedicated_path);
  auto* entry =
      manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(
          dedicated_path);
  ASSERT_TRUE(entry);
  entry->SetIsMagicanSignInSet();
  const auto mappings = base::DictValue()
                            .Set("owner/personal", owner_directory)
                            .Set("owner/work", dedicated_directory);
  local_state->SetDict(prefs::kMagicanWorkspaceProfiles, mappings.Clone());
  base::RunLoop saved;
  local_state->CommitPendingWrite(saved.QuitClosure());
  saved.Run();
  {
    base::ScopedAllowBlockingForTesting allow_blocking;
    EXPECT_TRUE(welcome::VerifyPairedJoinMapping(
        manager->user_data_dir(), "owner/work", dedicated_directory));
  }

  auto first_target =
      welcome::ResolvePairedBookmarkTarget(*owner, first_offer, first_pipe);
  auto second_target =
      welcome::ResolvePairedBookmarkTarget(*owner, second_offer, second_pipe);
  ASSERT_TRUE(first_target);
  ASSERT_TRUE(second_target);
  EXPECT_FALSE(first_target->personal);
  EXPECT_EQ(first_target->mapping_key, "owner/work");
  EXPECT_EQ(first_target->directory, dedicated_directory);
  EXPECT_EQ(first_target->sync_id, kWorkSyncProfile);
  EXPECT_EQ(second_target->mapping_key, first_target->mapping_key);
  EXPECT_EQ(second_target->directory, first_target->directory);
  EXPECT_EQ(second_target->sync_id, first_target->sync_id);
  EXPECT_NE(second_target->pending, first_target->pending);

  auto conflicting = mappings.Clone();
  conflicting.Set("another-owner/work", dedicated_directory);
  local_state->SetDict(prefs::kMagicanWorkspaceProfiles, conflicting.Clone());
  EXPECT_FALSE(
      welcome::ResolvePairedBookmarkTarget(*owner, first_offer, first_pipe));
  EXPECT_EQ(local_state->GetDict(prefs::kMagicanWorkspaceProfiles),
            conflicting);
  EXPECT_TRUE(first.join_posts().empty());
  EXPECT_TRUE(second.join_posts().empty());
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       PairedJoinRejectsMalformedEntireJournalBeforeFirstSend) {
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedAllowBaseSyncPrimitivesForTesting allow_transport_wait;
  base::ScopedTempDir owner;
  ASSERT_TRUE(owner.CreateUniqueTempDir());
  ASSERT_TRUE(WriteJoinResumeMarker(owner.GetPath()));
  JoinLoopbackHub primary("default", "personal", kPersonalSyncProfile, "one",
                          'a', FixtureSyncKey(1));
  JoinLoopbackHub secondary("work", "work", kWorkSyncProfile, "two", 'b',
                            FixtureSyncKey(2));
  ASSERT_TRUE(primary.Start());
  ASSERT_TRUE(secondary.Start());
  auto personal_pipe = MakeJoinAccess(primary, owner.GetPath(), 1);
  auto work_pipe = MakeJoinAccess(secondary, owner.GetPath(), 2);
  auto primary_offer = primary.offer();
  const auto selection = base::ListValue().Append("default").Append("work");
  const auto modes =
      base::DictValue().Set("personal", false).Set("work", false);
  std::vector<welcome::PairedWorkspaceEnrollment> secondaries;
  secondaries.emplace_back(work_pipe, secondary.offer());
  secondary.DropNextJoinReply();
  std::string journal;
  ASSERT_EQ(welcome::JoinPairedMemberships(
                secondaries, selection, personal_pipe, primary_offer, false,
                modes, base::DictValue(),
                base::MakeRefCounted<welcome::PairedJoinAttempt>(), &journal),
            welcome::PairedJoinOutcome::kMayHaveWritten);
  const auto plan = base::JSONReader::ReadDict(journal, base::JSON_PARSE_RFC);
  ASSERT_TRUE(plan);
  ASSERT_TRUE(plan->FindList("attempts"));
  ASSERT_EQ(plan->FindList("attempts")->size(), 2u);
  ASSERT_TRUE(welcome::ClearPairedJoinJournal(owner.GetPath(), journal));

  const auto& first = (*plan->FindList("attempts"))[0].GetDict();
  std::vector<base::DictValue> malformed;
  auto duplicate_id = plan->Clone();
  duplicate_id.FindList("attempts")
      ->back()
      .GetDict()
      .Set("attempt_id", *first.FindString("attempt_id"));
  malformed.push_back(std::move(duplicate_id));
  auto duplicate_workspace = plan->Clone();
  auto duplicate_row = first.Clone();
  duplicate_row.Set("attempt_id", "11111111-1111-4111-8111-111111111111");
  duplicate_workspace.FindList("attempts")->Append(std::move(duplicate_row));
  malformed.push_back(std::move(duplicate_workspace));
  auto extra_workspace = plan->Clone();
  auto extra_row = first.Clone();
  extra_row.Set("attempt_id", "22222222-2222-4222-8222-222222222222");
  extra_row.Set("workspace", "foreign");
  extra_row.FindDict("offer")->Set("workspace_id", "foreign");
  extra_workspace.FindList("attempts")->Append(std::move(extra_row));
  malformed.push_back(std::move(extra_workspace));
  auto multiple_primaries = plan->Clone();
  (*multiple_primaries.FindList("attempts"))[0].GetDict().Set("is_primary",
                                                              true);
  malformed.push_back(std::move(multiple_primaries));
  auto malformed_last_row = plan->Clone();
  malformed_last_row.FindList("attempts")->back().GetDict().Remove("binding");
  malformed.push_back(std::move(malformed_last_row));

  for (const auto& invalid : malformed) {
    const auto record = base::WriteJson(invalid);
    ASSERT_TRUE(record);
    ASSERT_TRUE(welcome::CreatePairedJoinJournal(owner.GetPath(), *record));
    EXPECT_FALSE(welcome::ReconcilePairedJoinJournal(
        owner.GetPath(), {personal_pipe, work_pipe}, selection, primary.offer(),
        false, base::MakeRefCounted<welcome::PairedJoinAttempt>(), true));
    EXPECT_EQ(secondary.receipt_reads(), 0);
    EXPECT_EQ(primary.receipt_reads(), 0);
    EXPECT_TRUE(primary.join_posts().empty());
    EXPECT_EQ(secondary.join_posts().size(), 1u);
    EXPECT_EQ(welcome::ReadPairedJoinJournal(owner.GetPath()).record, *record);
    EXPECT_TRUE(welcome::ClearPairedJoinJournal(owner.GetPath(), *record));
  }
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       PairedJoinIgnoresUnpublishedBytesAndReplaysPublishedId) {
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedAllowBaseSyncPrimitivesForTesting allow_transport_wait;
  base::ScopedTempDir owner;
  ASSERT_TRUE(owner.CreateUniqueTempDir());
  ASSERT_TRUE(WriteJoinResumeMarker(owner.GetPath()));

  // Simulate interruption while the private file is still being written.
  // No HTTP admission has run and there is no final journal name.
  const auto staging = owner.GetPath().AppendASCII(
      ".MagicanPairedJoinStaging-11111111-1111-4111-8111-111111111111");
  ASSERT_TRUE(base::WriteFile(staging, R"({"attempts":[)"));
  ASSERT_TRUE(base::SetPosixFilePermissions(staging, 0600));
  JoinLoopbackHub hub("default", "personal", kPersonalSyncProfile, "one", 'a',
                      FixtureSyncKey(1));
  ASSERT_TRUE(hub.Start());
  const auto pipe = MakeJoinAccess(hub, owner.GetPath(), 1);
  const auto offer = hub.offer();
  const auto selection = base::ListValue().Append("default");
  const auto recovered_absent = welcome::ReconcilePairedJoinJournal(
      owner.GetPath(), {pipe}, selection, offer, false,
      base::MakeRefCounted<welcome::PairedJoinAttempt>(), true);
  ASSERT_TRUE(recovered_absent);
  EXPECT_TRUE(recovered_absent->first.empty());
  EXPECT_TRUE(hub.join_posts().empty());

  // A selection change before the queued send reaches admission retires it.
  // The published plan remains for exact recovery without an HTTP POST.
  auto retired = base::MakeRefCounted<welcome::PairedJoinAttempt>();
  retired->SetAdmissionGuard(
      base::SequencedTaskRunner::GetCurrentDefault(),
      base::BindRepeating([] { return false; }));
  std::string journal;
  ASSERT_EQ(welcome::PairedJoinOutcome::kMayHaveWritten,
            welcome::JoinPairedMemberships(
                {}, selection, pipe, offer, false,
                base::DictValue().Set("personal", false), base::DictValue(),
                std::move(retired), &journal));
  ASSERT_FALSE(journal.empty());
  EXPECT_TRUE(hub.join_posts().empty());
  EXPECT_EQ(journal, welcome::ReadPairedJoinJournal(owner.GetPath()).record);
  const auto saved = base::JSONReader::ReadDict(journal, base::JSON_PARSE_RFC);
  ASSERT_TRUE(saved);
  const auto* row = FindJournalRow(*saved, "default");
  ASSERT_TRUE(row);
  const auto* id = row->FindString("attempt_id");
  ASSERT_TRUE(id);

  const auto recovered = welcome::ReconcilePairedJoinJournal(
      owner.GetPath(), {pipe}, selection, offer, false,
      base::MakeRefCounted<welcome::PairedJoinAttempt>(), true);
  ASSERT_TRUE(recovered);
  EXPECT_EQ(journal, recovered->first);
  EXPECT_EQ(hub.receipt_reads(), 1);
  const auto posts = hub.join_posts();
  ASSERT_EQ(posts.size(), 1u);
  const auto post = base::JSONReader::ReadDict(posts[0], base::JSON_PARSE_RFC);
  ASSERT_TRUE(post);
  ASSERT_TRUE(post->FindString("attempt_id"));
  EXPECT_EQ(*id, *post->FindString("attempt_id"));
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       PairedJoinReplayRequiresDurablePendingPublication) {
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedAllowBaseSyncPrimitivesForTesting allow_transport_wait;
  base::ScopedTempDir owner;
  ASSERT_TRUE(owner.CreateUniqueTempDir());
  ASSERT_TRUE(WriteJoinResumeMarker(owner.GetPath()));
  JoinLoopbackHub hub("default", "personal", kPersonalSyncProfile, "one", 'a',
                      FixtureSyncKey(1));
  ASSERT_TRUE(hub.Start());
  const auto pipe = MakeJoinAccess(hub, owner.GetPath(), 1);
  const auto offer = hub.offer();
  const auto selection = base::ListValue().Append("default");
  bool sync_available = false;
  int publication_checks = 0;
  auto sync_hook = welcome::OverrideJoinPublicationSyncForTesting(
      base::BindLambdaForTesting([&] {
        ++publication_checks;
        return sync_available;
      }));
  std::string journal;
  EXPECT_EQ(welcome::PairedJoinOutcome::kNotSent,
            welcome::JoinPairedMemberships(
                {}, selection, pipe, offer, false,
                base::DictValue().Set("personal", false), base::DictValue(),
                base::MakeRefCounted<welcome::PairedJoinAttempt>(), &journal));
  EXPECT_GT(publication_checks, 0);
  EXPECT_TRUE(hub.join_posts().empty());
  const auto visible = welcome::ReadPairedJoinJournal(owner.GetPath());
  ASSERT_EQ(welcome::PairedJournalState::kPresent, visible.state);
  const auto plan =
      base::JSONReader::ReadDict(visible.record, base::JSON_PARSE_RFC);
  ASSERT_TRUE(plan);
  const auto* row = FindJournalRow(*plan, "default");
  ASSERT_TRUE(row);
  const auto* original_id = row->FindString("attempt_id");
  ASSERT_TRUE(original_id);

  const auto reconcile = [&](bool allow_replay) {
    return welcome::ReconcilePairedJoinJournal(
        owner.GetPath(), {pipe}, selection, offer, false,
        base::MakeRefCounted<welcome::PairedJoinAttempt>(), allow_replay);
  };
  // An authenticated 404 can be read while publication is unsynced. Only
  // mutating replay needs the durable check, and a failed check sends nothing.
  const int before_read_only = publication_checks;
  EXPECT_FALSE(reconcile(/*allow_replay=*/false));
  EXPECT_EQ(hub.receipt_reads(), 1);
  EXPECT_EQ(publication_checks, before_read_only);
  EXPECT_FALSE(reconcile(/*allow_replay=*/true));
  EXPECT_EQ(hub.receipt_reads(), 2);
  EXPECT_GT(publication_checks, before_read_only);
  EXPECT_TRUE(hub.join_posts().empty());
  EXPECT_EQ(visible.record,
            welcome::ReadPairedJoinJournal(owner.GetPath()).record);

  sync_available = true;
  const auto replayed = reconcile(/*allow_replay=*/true);
  ASSERT_TRUE(replayed);
  EXPECT_EQ(visible.record, replayed->first);
  EXPECT_EQ(hub.receipt_reads(), 3);
  const auto posts = hub.join_posts();
  ASSERT_EQ(1u, posts.size());
  const auto sent =
      base::JSONReader::ReadDict(posts.front(), base::JSON_PARSE_RFC);
  ASSERT_TRUE(sent);
  const auto* replay_id = sent->FindString("attempt_id");
  ASSERT_TRUE(replay_id);
  EXPECT_EQ(*original_id, *replay_id);
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       PairedJoinKeepsVerifiedAndSkippedSetsSeparate) {
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedAllowBaseSyncPrimitivesForTesting allow_transport_wait;
  const auto personal_key = FixtureSyncKey(1);
  const auto work_key = FixtureSyncKey(2);
  JoinLoopbackHub primary("default", "personal", kPersonalSyncProfile, "one",
                          'a', personal_key);
  JoinLoopbackHub secondary("work", "work", kWorkSyncProfile, "two", 'b',
                            work_key);
  ASSERT_TRUE(primary.Start());
  ASSERT_TRUE(secondary.Start());
  using State = welcome::VerifiedPairedSyncCode::State;
  for (const bool primary_requires_code : {false, true}) {
    SCOPED_TRACE(primary_requires_code);
    base::ScopedTempDir owner;
    ASSERT_TRUE(owner.CreateUniqueTempDir());
    ASSERT_TRUE(WriteJoinResumeMarker(owner.GetPath()));
    const auto personal_pipe = MakeJoinAccess(primary, owner.GetPath(), 1);
    const auto work_pipe = MakeJoinAccess(secondary, owner.GetPath(), 2);
    const auto primary_offer = primary.offer();
    const auto secondary_offer = secondary.offer();
    const auto& verified_pipe =
        primary_requires_code ? personal_pipe : work_pipe;
    const auto& verified_offer =
        primary_requires_code ? primary_offer : secondary_offer;
    const auto& correct_key = primary_requires_code ? personal_key : work_key;
    const auto& wrong_key = primary_requires_code ? work_key : personal_key;
    EXPECT_EQ(welcome::VerifyPairedSyncCode(verified_pipe,
                                            verified_offer.Clone(), wrong_key)
                  .state,
              State::kWrongCode);
    EXPECT_EQ(welcome::VerifyPairedSyncCode(verified_pipe,
                                            verified_offer.Clone(), correct_key)
                  .state,
              State::kVerified);

    const auto selection = base::ListValue().Append("default").Append("work");
    const auto modes = base::DictValue()
                           .Set("personal", primary_requires_code)
                           .Set("work", !primary_requires_code);
    const auto choices = base::DictValue().Set(
        primary_requires_code ? "personal" : "work", "keep");
    std::vector<welcome::PairedWorkspaceEnrollment> secondaries;
    secondaries.emplace_back(work_pipe, secondary_offer.Clone());
    std::string journal;
    ASSERT_EQ(welcome::JoinPairedMemberships(
                  secondaries, selection, personal_pipe, primary_offer,
                  primary_requires_code, modes, choices,
                  base::MakeRefCounted<welcome::PairedJoinAttempt>(), &journal),
              welcome::PairedJoinOutcome::kJoined);
    const auto saved =
        base::JSONReader::ReadDict(journal, base::JSON_PARSE_RFC);
    ASSERT_TRUE(saved);
    ASSERT_TRUE(saved->FindDict("set_modes"));
    ASSERT_TRUE(saved->FindDict("bookmark_choices"));
    EXPECT_EQ(*saved->FindDict("set_modes"), modes);
    EXPECT_EQ(*saved->FindDict("bookmark_choices"), choices);

    auto recovered = welcome::ReconcilePairedJoinJournal(
        owner.GetPath(), {personal_pipe, work_pipe}, selection, primary.offer(),
        /*verified_code_present=*/false,
        base::MakeRefCounted<welcome::PairedJoinAttempt>(),
        /*allow_replay=*/false);
    ASSERT_TRUE(recovered);
    EXPECT_EQ(recovered->first, journal);
    EXPECT_EQ(welcome::ReadPairedJoinJournal(owner.GetPath()).record, journal);
  }
  EXPECT_EQ(primary.nigori_reads(), 2);
  EXPECT_EQ(secondary.nigori_reads(), 2);
  EXPECT_EQ(primary.join_posts().size(), 2u);
  EXPECT_EQ(secondary.join_posts().size(), 2u);
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       ScopedSyncRoutesRestoreEachProfileWithoutFallback) {
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedAllowBaseSyncPrimitivesForTesting allow_transport_wait;
  const auto owner = GetProfile()->GetPath();
  JoinLoopbackHub primary("default", "personal", kPersonalSyncProfile, "one",
                          'a', FixtureSyncKey(1));
  JoinLoopbackHub secondary("work", "work", kWorkSyncProfile, "two", 'b',
                            FixtureSyncKey(2));
  ASSERT_TRUE(primary.Start());
  ASSERT_TRUE(secondary.Start());
  auto personal_pipe = MakeJoinAccess(primary, owner, 1);
  auto work_pipe = MakeJoinAccess(secondary, owner, 2);

  auto roster = welcome::FetchJoinWorkspaces({personal_pipe, work_pipe});
  ASSERT_TRUE(roster);
  ASSERT_EQ(roster->size(), 2u);
  EXPECT_EQ((*roster)[0].GetDict().FindBool("paired"), true);
  EXPECT_EQ((*roster)[1].GetDict().FindBool("paired"), true);
  const auto offers =
      welcome::FetchPairedSyncOffers({personal_pipe, work_pipe}, std::nullopt);
  ASSERT_TRUE(offers);
  ASSERT_EQ(offers->size(), 2u);
  EXPECT_EQ((*offers)[0].first.lease, personal_pipe.lease);
  EXPECT_EQ((*offers)[1].first.lease, work_pipe.lease);

  auto other_principal = MakeJoinAccess(secondary, owner, 20);
  other_principal.principal = "different-principal";
  other_principal.bearer = "different-principal-fixture";
  auto other_hub = MakeJoinAccess(secondary, owner, 21);
  other_hub.engine_origin = GURL("https://other-hub.example/");
  other_hub.bearer = "different-origin-fixture";
  auto roster_override =
      OverrideLiveSyncPipeAccessesForTesting(base::BindLambdaForTesting([&] {
        // The impostors precede the exact row and share its local owner,
        // Workspace, peer, server and device. They must never supply a route.
        return std::vector<EdgeSyncPipeAccess>{personal_pipe, other_principal,
                                               other_hub, work_pipe};
      }));
  MaybeStartEdgeBrowser(*g_browser_process->profile_manager());

  const auto settings = [&](const EdgeSyncPipeAccess& access,
                            std::string_view profile_id) {
    TestingPrefServiceSimple prefs;
    prefs.registry()->RegisterStringPref(sync::kSyncProfileIdPref, "");
    prefs.registry()->RegisterStringPref(sync::kSyncRoutePref, "");
    prefs.registry()->RegisterDictionaryPref(sync::kSyncPipeScopePref);
    prefs.SetString(sync::kSyncProfileIdPref, std::string(profile_id));
    prefs.SetString(sync::kSyncRoutePref, sync::kRoutePipe);
    prefs.SetDict(sync::kSyncPipeScopePref,
                  base::DictValue()
                      .Set("owner", owner.AsUTF8Unsafe())
                      .Set("principal", access.principal)
                      .Set("origin", access.engine_origin.spec())
                      .Set("workspace", access.workspace)
                      .Set("device", access.device_id)
                      .Set("server", access.lease->server_id())
                      .Set("peer", access.lease->peer_node_id())
                      .Set("sync_profile", profile_id));
    return sync::ReadSyncSettings(prefs);
  };
  const auto personal = settings(personal_pipe, kPersonalSyncProfile);
  const auto work = settings(work_pipe, kWorkSyncProfile);
  ASSERT_TRUE(personal);
  ASSERT_TRUE(work);
  const auto check_route = [](sync::MagicanSyncRoutes& route,
                              const EdgeSyncPipeAccess& expected,
                              std::string_view profile_id) {
    auto request = route.TakeRequest();
    ASSERT_TRUE(request);
    EXPECT_EQ(request->url,
              expected.lease->effective_origin().Resolve(
                  base::StrCat({kPairedSyncPrefix, profile_id, "/command/"})));
    EXPECT_EQ(request->headers.GetHeader("X-Magician-Device-Id"),
              expected.device_id);
    EXPECT_EQ(request->headers.GetHeader("Authorization"),
              "Bearer " + expected.bearer);
    EXPECT_EQ(request->lease, expected.lease);
  };

  {
    auto personal_route =
        base::MakeRefCounted<sync::MagicanSyncRoutes>(*personal);
    auto work_route = base::MakeRefCounted<sync::MagicanSyncRoutes>(*work);
    personal_route->Refresh();
    work_route->Refresh();
    check_route(*personal_route, personal_pipe, kPersonalSyncProfile);
    check_route(*work_route, work_pipe, kWorkSyncProfile);
  }

  // Recreate transport owners from the same saved associations. A scoped
  // reconnect must leave Personal alone and never substitute its pipe for Work.
  auto personal_route =
      base::MakeRefCounted<sync::MagicanSyncRoutes>(*personal);
  auto work_route = base::MakeRefCounted<sync::MagicanSyncRoutes>(*work);
  personal_route->Refresh();
  work_route->Refresh();
  RetireFixtureLease(work_pipe);
  roster = welcome::FetchJoinWorkspaces({personal_pipe, work_pipe});
  ASSERT_TRUE(roster);
  ASSERT_EQ(roster->size(), 2u);
  EXPECT_EQ((*roster)[0].GetDict().FindBool("paired"), true);
  EXPECT_EQ((*roster)[1].GetDict().FindBool("paired"), false);
  EXPECT_FALSE(work_route->TakeRequest());
  check_route(*personal_route, personal_pipe, kPersonalSyncProfile);
  work_pipe = personal_pipe;
  work_route->Refresh();
  EXPECT_FALSE(work_route->TakeRequest());
  work_pipe = MakeJoinAccess(secondary, owner, 3);
  work_pipe.principal = "different-principal";
  work_route->Refresh();
  EXPECT_FALSE(work_route->TakeRequest());
  work_pipe.principal = "owner";
  work_pipe.engine_origin = GURL("https://other-hub.example/");
  work_route->Refresh();
  EXPECT_FALSE(work_route->TakeRequest());
  work_pipe.engine_origin = GURL("https://engine.example/");
  work_route->Refresh();
  check_route(*work_route, work_pipe, kWorkSyncProfile);
  check_route(*personal_route, personal_pipe, kPersonalSyncProfile);
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       PairedJoinKeepsThreeWorkspaceRowsInOneSignInSet) {
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::ScopedAllowBaseSyncPrimitivesForTesting allow_transport_wait;
  base::ScopedTempDir owner;
  ASSERT_TRUE(owner.CreateUniqueTempDir());
  ASSERT_TRUE(WriteJoinResumeMarker(owner.GetPath()));
  const auto key = FixtureSyncKey(1);
  JoinLoopbackHub first("work", "work", kWorkSyncProfile, "first", 'a', key);
  JoinLoopbackHub second("team", "work", kWorkSyncProfile, "second", 'b', key);
  JoinLoopbackHub third("lab", "work", kWorkSyncProfile, "third", 'c', key);
  ASSERT_TRUE(first.Start());
  ASSERT_TRUE(second.Start());
  ASSERT_TRUE(third.Start());
  const auto first_pipe = MakeJoinAccess(first, owner.GetPath(), 1);
  const auto second_pipe = MakeJoinAccess(second, owner.GetPath(), 2);
  const auto third_pipe = MakeJoinAccess(third, owner.GetPath(), 3);
  const auto primary_offer = first.offer();
  const auto selection =
      base::ListValue().Append("work").Append("team").Append("lab");
  const auto modes = base::DictValue().Set("work", false);
  std::vector<welcome::PairedWorkspaceEnrollment> secondaries;
  auto conflicting = second.offer();
  conflicting.FindDict("profile")->Set("id", kPersonalSyncProfile);
  secondaries.emplace_back(second_pipe, std::move(conflicting));
  secondaries.emplace_back(third_pipe, third.offer());
  std::string journal;
  EXPECT_EQ(welcome::JoinPairedMemberships(
                secondaries, selection, first_pipe, primary_offer, false, modes,
                base::DictValue(),
                base::MakeRefCounted<welcome::PairedJoinAttempt>(), &journal),
            welcome::PairedJoinOutcome::kNotSent);
  EXPECT_TRUE(first.join_posts().empty());
  EXPECT_TRUE(second.join_posts().empty());
  EXPECT_TRUE(third.join_posts().empty());
  EXPECT_EQ(welcome::ReadPairedJoinJournal(owner.GetPath()).state,
            welcome::PairedJournalState::kAbsent);

  secondaries[0].second = second.offer();
  ASSERT_EQ(welcome::JoinPairedMemberships(
                secondaries, selection, first_pipe, primary_offer, false, modes,
                base::DictValue(),
                base::MakeRefCounted<welcome::PairedJoinAttempt>(), &journal),
            welcome::PairedJoinOutcome::kJoined);
  const auto saved = base::JSONReader::ReadDict(journal, base::JSON_PARSE_RFC);
  ASSERT_TRUE(saved);
  ASSERT_TRUE(saved->FindList("attempts"));
  EXPECT_EQ(saved->FindList("attempts")->size(), 3u);
  EXPECT_EQ(*saved->FindDict("set_modes"), modes);
  for (auto* hub : {&first, &second, &third}) {
    const auto* row = FindJournalRow(*saved, hub->workspace());
    ASSERT_TRUE(row);
    const auto offer = hub->offer();
    EXPECT_EQ(*row->FindDict("binding"), *offer.FindDict("binding"));
    EXPECT_EQ(*row->FindString("pipe_stamp"), *offer.FindString("pipe_stamp"));
    EXPECT_EQ(*row->FindString("sync_profile"), kWorkSyncProfile);
    EXPECT_EQ(hub->join_posts().size(), 1u);
  }
}

IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       ReopensTheBridgeAfterASelectedLeaseIsLost) {
  base::test::ScopedRunLoopTimeout timeout(FROM_HERE, base::Seconds(15));
  base::RunLoop first_connected;
  base::RunLoop second_connected;
  net::test_server::EmbeddedTestServer first_server;
  net::test_server::EmbeddedTestServer second_server;
  RegisterFixtureBridge(first_server, first_connected.QuitClosure());
  RegisterFixtureBridge(second_server, second_connected.QuitClosure());
  ASSERT_TRUE(first_server.Start());
  ASSERT_TRUE(second_server.Start());

  base::ScopedTempDir root;
  ASSERT_TRUE(root.CreateUniqueTempDir());
  const auto run =
      base::MakeAbsoluteFilePath(root.GetPath()).AppendASCII("run");
  ASSERT_TRUE(base::CreateDirectory(run));
  ASSERT_TRUE(base::SetPosixFilePermissions(run, 0700));
  const auto marker = run.AppendASCII(
      ScopedRuntimeOwnerMarker(root.GetPath(), "edge-client.owner"));
  ASSERT_TRUE(base::WriteFile(marker, "browser\n"));
  ASSERT_TRUE(base::SetPosixFilePermissions(marker, 0600));
  const GURL origin("https://engine.example/");
  const iroh::PipeTarget target{
      .server_id = "2ce1f743-873c-4c2b-81b6-e3bac0e266d5",
      .peer_node_id = "did:key:z" + std::string(47, 'A'),
      .paired_local_key = "did:key:z" + std::string(47, 'B'),
      .direct = {"192.168.1.9:49152"},
      .relays = {},
  };

  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterDictionaryPref(prefs::kMagicanEdgeBrowserControl);
  prefs.registry()->RegisterDictionaryPref(prefs::kMagicanEdgeIrohSelection);
  auto selection =
      SealEdgePipeTarget(target, {origin, kWorkspace, kDevice, kCredential});
  ASSERT_TRUE(selection);
  const auto parsed_origin = credential::ParseApiOrigin(origin.spec());
  ASSERT_TRUE(parsed_origin);
  const auto own_key = credential::EdgeWorkspaceKeychainAccount(
      *parsed_origin, "owner", kWorkspace);
  const auto other_key = credential::EdgeWorkspaceKeychainAccount(
      *parsed_origin, "owner", "other");
  auto other = SealEdgePipeTarget(target, {origin, "other", "other-device", "other-token"});
  ASSERT_TRUE(other);
  auto selections = base::DictValue().Set(origin.spec(), std::move(*selection));
  selections.Set(other_key, std::move(*other));
  prefs.SetDict(prefs::kMagicanEdgeIrohSelection, std::move(selections));

  base::RunLoop refresh_started;
  const GURL reach_url("https://engine.example/api/magician/v2/devices/me");
  network::TestURLLoaderFactory https;
  https.SetInterceptor(
      base::BindLambdaForTesting([&](const network::ResourceRequest& request) {
        EXPECT_EQ(request.url, reach_url);
        EXPECT_EQ(request.method, "GET");
        EXPECT_EQ(request.headers.GetHeader("Authorization"),
                  "Bearer fixture-credential");
        refresh_started.Quit();
      }));
  EdgeConfiguration config{
      .runtime_root = root.GetPath(),
      .origin = origin,
      .credential_revision = 1,
      .engine_session_active = true,
      .cua_operations = {},
      .messages_available = false,
      .pipe_lease = MakeFixtureLease(first_server.GetURL("/"), target, 1),
      .private_run_dir_for_testing =
          base::MakeAbsoluteFilePath(root.GetPath()).AppendASCII("run"),
  };
  auto fresh_target = target;
  fresh_target.direct = {"192.168.1.22:49152"};
  FixtureCredentials credentials;
  EdgeService* reopening_service = nullptr;
  EdgeService service(
      credentials, base::BindRepeating([]() -> network::mojom::NetworkContext* {
        return nullptr;
      }),
      https.GetSafeWeakWrapper(), &prefs, GetProfile(),
      base::BindLambdaForTesting(
          [&](const base::DictValue& reach, const iroh::PipePairingPin& pin)
              -> base::expected<void, iroh::PipeReachError> {
            auto parsed = iroh::TargetForPairedReach(reach, pin);
            EXPECT_TRUE(parsed.has_value());
            if (parsed.has_value()) {
              EXPECT_EQ(*parsed, fresh_target);
            }
            config.pipe_lease =
                MakeFixtureLease(second_server.GetURL("/"), target, 2);
            reopening_service->Configure(config);
            return {};
          }));
  reopening_service = &service;
  service.Configure(config);
  first_connected.Run();
  EXPECT_EQ(service.EffectiveEngineBaseUrl(), first_server.GetURL("/"));
  EXPECT_TRUE(service.HasLivePairedIrohRoute());

  config.pipe_lease.reset();
  service.Configure(config);
  service.ReportIrohRouteUnavailable();
  EXPECT_TRUE(service.GetStatus().iroh_selected);
  EXPECT_FALSE(service.EffectiveEngineBaseUrl());
  EXPECT_FALSE(service.HasLivePairedIrohRoute());
  refresh_started.Run();

  auto reach = EdgeReachForTarget(fresh_target);
  reach.Set("public_origin", "https://engine.example");
  auto reply = base::WriteJson(base::DictValue()
                                   .Set("workspace", kWorkspace)
                                   .Set("device_id", kDevice)
                                   .Set("reach", std::move(reach)));
  ASSERT_TRUE(reply);
  ASSERT_TRUE(
      https.SimulateResponseForPendingRequest(reach_url.spec(), *reply));
  second_connected.Run();
  EXPECT_EQ(service.EffectiveEngineBaseUrl(), second_server.GetURL("/"));
  const auto& scoped = prefs.GetDict(prefs::kMagicanEdgeIrohSelection);
  const auto* own = scoped.FindDict(own_key);
  ASSERT_TRUE(own);
  EXPECT_TRUE(OpenEdgePipeTarget(*own, {origin, kWorkspace, kDevice, kCredential}));
  EXPECT_FALSE(OpenEdgePipeTarget(*own, {origin, "other", "other-device", "other-token"}));
  EXPECT_TRUE(scoped.contains(other_key));
  service.SelectHttpsTransport();
  EXPECT_FALSE(prefs.GetDict(prefs::kMagicanEdgeIrohSelection).contains(own_key));
  EXPECT_TRUE(prefs.GetDict(prefs::kMagicanEdgeIrohSelection).contains(other_key));
  service.Configure(std::nullopt);
}

// The Connect flow against a relay-hosted engine, from the Devices handoff
// to an authenticated Edge session over HTTPS. The selected origin is
// injected: in production it comes from the settings document and the
// Keychain engine session (edge_native_platform.cc ReadSelectedEngine), which
// a browser test must not read. Edge Settings' Enroll action opens the same
// GetEnrollmentSettingsUrl handoff as Connect's edgeOpenDevices.
IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       HostedRelayEngineEnrollsThroughConnect) {
  base::ScopedAllowBlockingForTesting allow_blocking;
  const std::string fixture = ReadHostedFixture();
  ASSERT_FALSE(fixture.empty());
  base::ScopedTempDir root;
  ASSERT_TRUE(root.CreateUniqueTempDir());
  ASSERT_FALSE(WriteBrowserOwnerMarker(root).empty());

  host_resolver()->AddRule("*", "127.0.0.1");
  net::EmbeddedTestServer https_server(net::EmbeddedTestServer::TYPE_HTTPS);
  https_server.SetSSLConfig(net::EmbeddedTestServer::CERT_TEST_NAMES);
  ASSERT_TRUE(https_server.InitializeAndListen());
  const GURL origin = https_server.GetURL(kHostedHost, "/");
  const std::string served_origin = url::Origin::Create(origin).Serialize();
  https_server.RegisterRequestHandler(
      base::BindRepeating(&ServeHostedEngine, fixture, served_origin));
  RegisterHostedBridge(https_server);
  https_server.StartAcceptingConnections();

  std::optional<std::string> stored_profile;
  auto edge = OverrideEdgeBrowserForTesting(
      *g_browser_process->profile_manager(),
      std::make_unique<HostedEdgePlatform>(
          EdgeConfiguration{
              .runtime_root = root.GetPath(),
              .origin = origin,
              .credential_revision = 1,
              .engine_session_active = true,
              .cua_operations = {},
              .messages_available = false,
              .private_run_dir_for_testing =
                  base::MakeAbsoluteFilePath(root.GetPath()).AppendASCII("run"),
          },
          &stored_profile));
  auto* service = GetEdgeSettingsService(*GetProfile());
  ASSERT_TRUE(service);
  ASSERT_TRUE(base::test::RunUntil([service] {
    const auto status = service->GetStatus();
    return status.owner && !status.working;
  }));
  ASSERT_FALSE(service->GetStatus().enrolled);

  // Devices handoff: Edge Settings' Enroll button opens the hosted server's
  // own Devices page in a normal tab.
  const GURL settings_url(kEdgeSettingsUrl);
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), settings_url));
  content::WebContents* first_settings =
      browser()->GetTabStripModel()->GetActiveWebContents();
  GURL::Replacements devices;
  devices.SetPathStr(kDevicesPagePath);
  devices.SetRefStr("devices");
  const GURL devices_url = origin.ReplaceComponents(devices);
  EXPECT_EQ(devices_url, service->GetEnrollmentSettingsUrl());
  content::TestNavigationObserver devices_opened(devices_url);
  devices_opened.StartWatchingNewWebContents();
  ASSERT_TRUE(content::ExecJs(first_settings, "chrome.send('enroll');"));
  devices_opened.Wait();
  content::WebContents* devices_page =
      browser()->GetTabStripModel()->GetActiveWebContents();
  ASSERT_EQ(devices_url, devices_page->GetLastCommittedURL());

  // The page's one-time link stages the ticket and opens Edge Settings.
  content::TestNavigationObserver settings_opened(settings_url);
  settings_opened.StartWatchingNewWebContents();
  content::SimulateMouseClickOrTapElementWithId(devices_page, "connect");
  settings_opened.Wait();
  ASSERT_TRUE(service->GetStatus().confirmation_pending);

  // Edge Settings' Confirm button sends exactly this message.
  content::WebContents* settings =
      browser()->GetTabStripModel()->GetActiveWebContents();
  ASSERT_NE(devices_page, settings);
  ASSERT_EQ(settings_url, settings->GetLastCommittedURL());
  ASSERT_TRUE(content::ExecJs(settings, "chrome.send('confirm');"));
  ASSERT_TRUE(base::test::RunUntil([service] {
    const auto status = service->GetStatus();
    return status.enrolled && !status.working;
  }));

  // The stored pairing has no Access pair and an empty header set bound to
  // the label origin.
  ASSERT_TRUE(stored_profile);
  const auto profile =
      base::JSONReader::ReadDict(*stored_profile, base::JSON_PARSE_RFC);
  ASSERT_TRUE(profile);
  const auto* profile_origin = profile->FindString("origin");
  ASSERT_TRUE(profile_origin);
  EXPECT_EQ(served_origin, *profile_origin);
  EXPECT_FALSE(profile->contains("cloudflare_access"));
  const auto* gateway_origin =
      profile->FindStringByDottedPath("outer_gateway_headers.origin");
  ASSERT_TRUE(gateway_origin);
  EXPECT_EQ(served_origin, *gateway_origin);
  const auto* gateway_headers =
      profile->FindListByDottedPath("outer_gateway_headers.headers");
  ASSERT_TRUE(gateway_headers);
  EXPECT_TRUE(gateway_headers->empty());

  // Enrollment opens the Edge bridge on the hosted origin. The fixture
  // bridge admits the stored bearer and accepts the hello.
  ASSERT_TRUE(base::test::RunUntil(
      [service] { return service->GetStatus().connected; }));
  EXPECT_EQ(service->EffectiveEngineBaseUrl(), origin);

  ASSERT_TRUE(base::test::RunUntil([service] {
    service->RefreshRouteAdvertisement();
    return service->GetStatus().peer_advertised;
  }));
  const auto status = service->GetStatus();
  EXPECT_TRUE(status.https_advertised);
  EXPECT_FALSE(status.lan_advertised);
  EXPECT_FALSE(status.iroh_selected);
  const auto public_status = GetPublicEdgeStatus(*GetProfile());
  EXPECT_EQ(public_status.FindBool("connected"), true);
  const auto* routes = public_status.FindList("advertisedRoutes");
  ASSERT_TRUE(routes);
  EXPECT_EQ(*routes, base::ListValue().Append("https").Append("peer"));
}

// Peer-to-peer to a relay-hosted engine: the selection pinned from its reach
// names only our relay, the HTTPS reach check sends no gateway headers, and
// the pipe opens with the relay URL inside the native bounds. The fixture
// server stands in for the helper's loopback port.
IN_PROC_BROWSER_TEST_F(EdgePipeBrowserTest,
                       HostedRelayEngineConnectsPeerToPeerThroughItsRelay) {
  base::ScopedAllowBlockingForTesting allow_blocking;
  base::test::ScopedRunLoopTimeout timeout(FROM_HERE, base::Seconds(15));
  const std::string fixture = ReadHostedFixture();
  ASSERT_FALSE(fixture.empty());
  const auto documents =
      base::JSONReader::ReadDict(fixture, base::JSON_PARSE_RFC);
  ASSERT_TRUE(documents);
  const auto* exchange = documents->FindDict("enrollment_exchange");
  const auto* devices_me = documents->FindDict("devices_me");
  ASSERT_TRUE(exchange && devices_me);
  const auto* device = exchange->FindString("device_id");
  ASSERT_TRUE(device);
  const auto exchange_reply = base::WriteJson(*exchange);
  const auto reach_reply = base::WriteJson(*devices_me);
  ASSERT_TRUE(exchange_reply && reach_reply);

  base::RunLoop connected;
  net::test_server::EmbeddedTestServer pipe_server;
  RegisterFixtureBridge(pipe_server, connected.QuitClosure());
  ASSERT_TRUE(pipe_server.Start());
  base::ScopedTempDir root;
  ASSERT_TRUE(root.CreateUniqueTempDir());
  ASSERT_FALSE(WriteBrowserOwnerMarker(root).empty());

  const GURL origin(base::StrCat({"https://", kHostedHost, "/"}));
  const auto stored = DecodeEnrolledProfile(origin, *device, *exchange_reply);
  ASSERT_TRUE(stored);
  StoredCredentials credentials(*stored);
  const EdgePairingKey pairing{origin, "default", *device, kHostedBearer};
  // What peer-to-peer setup pins once the helper has returned this browser's
  // key (OnIrohDiscovery).
  const auto target =
      ParseEdgePairedReach(*reach_reply, kHostedLocalKey, pairing);
  ASSERT_TRUE(target);
  EXPECT_TRUE(target->direct.empty());
  EXPECT_EQ(std::vector<std::string>{kHostedRelay}, target->relays);

  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterDictionaryPref(prefs::kMagicanEdgeBrowserControl);
  prefs.registry()->RegisterDictionaryPref(prefs::kMagicanEdgeIrohSelection);
  auto selection = SealEdgePipeTarget(*target, pairing);
  ASSERT_TRUE(selection);
  prefs.SetDict(prefs::kMagicanEdgeIrohSelection,
                base::DictValue().Set(origin.spec(), std::move(*selection)));

  const GURL reach_url = origin.Resolve(kDevicesMePath);
  int reach_reads = 0;
  network::TestURLLoaderFactory https;
  https.SetInterceptor(
      base::BindLambdaForTesting([&](const network::ResourceRequest& request) {
        ++reach_reads;
        EXPECT_EQ(request.url, reach_url);
        EXPECT_EQ(request.method, "GET");
        EXPECT_EQ(request.headers.GetHeader("Authorization"),
                  base::StrCat({"Bearer ", kHostedBearer}));
        EXPECT_EQ(request.headers.GetHeader("X-Magician-Device-Id"), *device);
        // The empty gateway set adds nothing to the device headers.
        EXPECT_EQ(request.headers.GetHeaderVector().size(), 2u);
      }));
  https.AddResponse(reach_url.spec(), *reach_reply);

  EdgeConfiguration config{
      .runtime_root = root.GetPath(),
      .origin = origin,
      .credential_revision = 1,
      .engine_session_active = true,
      .cua_operations = {},
      .messages_available = false,
      .private_run_dir_for_testing =
          base::MakeAbsoluteFilePath(root.GetPath()).AppendASCII("run"),
  };
  std::optional<iroh::PipeTarget> opened;
  EdgeService* opening_service = nullptr;
  EdgeService service(
      credentials, base::BindRepeating([]() -> network::mojom::NetworkContext* {
        return nullptr;
      }),
      https.GetSafeWeakWrapper(), &prefs, GetProfile(),
      base::BindLambdaForTesting(
          [&](const base::DictValue& reach, const iroh::PipePairingPin& pin)
              -> base::expected<void, iroh::PipeReachError> {
            // The bounds the native pipe applies before it dials.
            auto parsed = iroh::TargetForPairedReach(reach, pin);
            if (!parsed.has_value()) {
              return base::unexpected(parsed.error());
            }
            opened = *parsed;
            config.pipe_lease =
                MakeFixtureLease(pipe_server.GetURL("/"), *parsed, 1);
            opening_service->Configure(config);
            return {};
          }));
  opening_service = &service;
  service.Configure(config);
  connected.Run();

  ASSERT_TRUE(opened);
  EXPECT_EQ(*target, *opened);
  EXPECT_EQ(std::vector<std::string>{kHostedRelay}, opened->relays);
  EXPECT_EQ(1, reach_reads);
  EXPECT_EQ(service.EffectiveEngineBaseUrl(), pipe_server.GetURL("/"));
  const auto status = service.GetStatus();
  EXPECT_TRUE(status.enrolled);
  EXPECT_TRUE(status.iroh_selected);
  EXPECT_TRUE(status.peer_advertised);
  EXPECT_TRUE(status.https_advertised);
  EXPECT_FALSE(status.lan_advertised);
  service.Configure(std::nullopt);
}

}  // namespace magican::edge
