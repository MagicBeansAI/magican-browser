// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_pipe.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/base_paths.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/path_service.h"
#include "base/run_loop.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/task/bind_post_task.h"
#include "base/test/bind.h"
#include "base/test/run_until.h"
#include "base/test/scoped_run_loop_timeout.h"
#include "base/threading/thread_restrictions.h"
#include "base/time/time.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/magican/common/private_run_dir.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/edge/edge_browser.h"
#include "chrome/browser/magican/edge/edge_enrollment.h"
#include "chrome/browser/magican/edge/edge_service.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/pref_names.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/ui_test_utils.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "content/public/test/test_navigation_observer.h"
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
};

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
