// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <string>
#include <utility>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/run_loop.h"
#include "base/task/bind_post_task.h"
#include "base/test/bind.h"
#include "base/test/scoped_run_loop_timeout.h"
#include "chrome/browser/magican/edge/edge_service.h"
#include "chrome/browser/ui/browser.h"
#include "chrome/common/pref_names.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "content/public/test/browser_test.h"
#include "net/test/embedded_test_server/create_websocket_handler.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "net/test/embedded_test_server/websocket_connection.h"
#include "net/test/embedded_test_server/websocket_handler.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/weak_wrapper_shared_url_loader_factory.h"
#include "services/network/test/test_url_loader_factory.h"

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
  const auto run = root.GetPath().AppendASCII("run");
  ASSERT_TRUE(base::CreateDirectory(run));
  const auto marker = run.AppendASCII("edge-client.owner");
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
  prefs.SetDict(prefs::kMagicanEdgeIrohSelection,
                base::DictValue().Set(origin.spec(), std::move(*selection)));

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
  };
  auto fresh_target = target;
  fresh_target.direct = {"192.168.1.22:49152"};
  FixtureCredentials credentials;
  EdgeService* reopening_service = nullptr;
  EdgeService service(
      credentials, base::BindRepeating([]() -> network::mojom::NetworkContext* {
        return nullptr;
      }),
      https.GetSafeWeakWrapper(), &prefs, browser()->profile(),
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

  config.pipe_lease.reset();
  service.Configure(config);
  service.ReportIrohRouteUnavailable();
  EXPECT_TRUE(service.GetStatus().iroh_selected);
  EXPECT_FALSE(service.EffectiveEngineBaseUrl());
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
  service.Configure(std::nullopt);
}

}  // namespace magican::edge
