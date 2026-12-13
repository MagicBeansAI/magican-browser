// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/runtime_lifecycle_service.h"

#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/barrier_callback.h"
#include "base/environment.h"
#include "base/feature_list.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/notreached.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "chrome/browser/magican/common/private_run_dir.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/runtime/activation_restart.h"
#include "chrome/browser/magican/runtime/app_update_service.h"
#include "chrome/browser/magican/runtime/connect_route_operation.h"
#include "chrome/browser/magican/runtime/container_create.h"
#include "chrome/browser/magican/runtime/container_runtime.h"
#include "chrome/browser/magican/runtime/container_update.h"
#include "chrome/browser/magican/runtime/desktop_config.h"
#include "chrome/browser/magican/runtime/image_update.h"
#include "chrome/browser/magican/runtime/launch_agent_mac.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "chrome/browser/magican/runtime/port_check.h"
#include "chrome/browser/magican/runtime/registry_digest_fetch.h"
#include "chrome/browser/magican/runtime/runtime_facts.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/runtime/setup_plan.h"
#include "chrome/browser/magican/runtime/setup_records.h"
#include "chrome/browser/magican/runtime/setup_runner.h"
#include "chrome/browser/magican/runtime/tool_runner.h"
#include "chrome/browser/magican/runtime/uninstall_plan.h"
#include "chrome/browser/magican/runtime/uninstall_runner.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/common/magican_features.h"
#include "net/base/load_flags.h"
#include "net/base/net_errors.h"
#include "net/http/http_response_headers.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/fetch_api.mojom-shared.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "url/gurl.h"

namespace magican::runtime {
namespace {

using Reply = RuntimeLifecycleService::Reply;
using ReplyCallback = RuntimeLifecycleService::ReplyCallback;

// check_local_services' client timeout (health.rs:179-182).
constexpr base::TimeDelta kHealthTimeout = base::Seconds(2);
constexpr size_t kMaxHealthBodyBytes = 64 * 1024;

// Tauri's answer when it has no container runtime (commands.rs:1817,1842,1864).
constexpr char kNoRuntime[] = "No runtime available";
constexpr char kNotAvailable[] = "This command is not available here.";
// apply_setup_selection's waits (setup.rs:320,329) and execute_native_setup's
// (:911,916).
constexpr base::TimeDelta kConnectHealthTimeout = base::Seconds(12);
constexpr base::TimeDelta kNativeHealthTimeout = base::Seconds(120);
constexpr char kOfferChanged[] = "The offered app update changed. Check again.";

// The page's install reply. A manual download keeps the verified URL. A
// restart tells the card to offer Restart to finish. Anything else is the
// error string.
Reply AppApplyReply(AppUpdateApplyResult result) {
  if (result.manual_download.is_valid()) {
    return Reply(base::Value(
        base::DictValue()
            .Set("manual_download_url", result.manual_download.spec())
            .Set("app_update_error", std::move(result.error))
            .Set("restart_pending", false)));
  }
  if (!result.restarting) {
    return Reply(base::unexpected(std::move(result.error)));
  }
  return Reply(base::Value(base::DictValue().Set("restart_pending", true)));
}

// Every child runs under the watchdog, which waits on the child.
constexpr base::TaskTraits kBlockingTraits = {
    base::MayBlock(), base::WithBaseSyncPrimitives(),
    base::TaskPriority::USER_VISIBLE,
    base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN};

constexpr net::NetworkTrafficAnnotationTag kHealthTrafficAnnotation =
    net::DefineNetworkTrafficAnnotation("magican_runtime_health", R"(
        semantics {
          sender: "Magican runtime lifecycle"
          description:
            "Checks whether the user's Magician engine and Magicutor answer "
            "on their /health endpoints, as the Magican desktop app's status "
            "check does. Magicutor is always on this computer. The engine is "
            "on this computer unless the user configured a remote engine "
            "origin in magician.toml."
          trigger:
            "The Magican setup page asks for the runtime status, or the "
            "Mac menu bar refreshes its status."
          data: "None. A GET without cookies or credentials."
          destination: OTHER
          destination_other:
            "The user's own Magician engine and Magicutor services."
          internal {
            contacts {
              owners: "//chrome/browser/magican/runtime/BUILD.gn"
            }
          }
          user_data {
            type: NONE
          }
          last_reviewed: "2026-12-02"
        }
        policy {
          cookies_allowed: NO
          setting:
            "Only sent while the Magican setup page is open and asks for "
            "the runtime status."
          policy_exception_justification:
            "A status check of the user's own services."
        })");

void OnHealthBody(std::unique_ptr<network::SimpleURLLoader> loader,
                  base::OnceCallback<void(bool)> done,
                  std::optional<std::string> body) {
  const network::mojom::URLResponseHead* head = loader->ResponseInfo();
  const int status = head && head->headers ? head->headers->response_code() : 0;
  // A body over the cap could hide a non-ok status that Tauri, which reads
  // it all, would see; it is not healthy (self r1 M6, r2 m1).
  if (!body && loader->NetError() == net::ERR_INSUFFICIENT_RESOURCES) {
    std::move(done).Run(false);
    return;
  }
  std::move(done).Run(IsHealthyResponse(status, body));
}

void ProbeHealth(network::SharedURLLoaderFactory* factory,
                 const GURL& url,
                 base::OnceCallback<void(bool)> done) {
  if (!factory || !url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
    std::move(done).Run(false);
    return;
  }
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = url;
  request->method = "GET";
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->load_flags = net::LOAD_DISABLE_CACHE;
  std::unique_ptr<network::SimpleURLLoader> loader =
      network::SimpleURLLoader::Create(std::move(request),
                                       kHealthTrafficAnnotation);
  loader->SetTimeoutDuration(kHealthTimeout);
  // A non-2xx answer is "unhealthy", not a transport failure.
  loader->SetAllowHttpErrorResults(true);
  network::SimpleURLLoader* const raw_loader = loader.get();
  raw_loader->DownloadToString(
      factory,
      base::BindOnce(&OnHealthBody, std::move(loader), std::move(done)),
      kMaxHealthBodyBytes);
}

constexpr auto kSupervisorClientTimeout = base::Seconds(46);

struct NativeTrayTarget {
  base::FilePath executable;
  base::FilePath runtime_root;
  std::string pid;
  std::string owner;
};

// The installed client's Unix socket checks the peer's UID, PID and
// executable. The returned lifetime token also rules out reuse of that PID.
std::optional<NativeTrayTarget> OwnedNativeSupervisor(
    const RuntimeFacts& facts) {
  const auto prefix = InstallPrefix(facts.home);
  if (prefix.empty() || !facts.installed_by_desktop) {
    return std::nullopt;
  }
  const auto executable =
      base::MakeAbsoluteFilePath(prefix.AppendASCII("magic-supervisor.bin"));
  if (executable.empty()) {
    return std::nullopt;
  }
  SystemLaunchctlRunner launchctl;
  const auto job = launchctl.Run({"print", ServiceTarget(geteuid())});
  if (!job.success) {
    return std::nullopt;
  }
  uint32_t pid = 0;
  for (const auto line :
       base::SplitStringPiece(job.output, "\n", base::TRIM_WHITESPACE,
                              base::SPLIT_WANT_NONEMPTY)) {
    if (line.starts_with("pid = ")) {
      if (pid || !base::StringToUint(line.substr(6), &pid) || pid < 2) {
        return std::nullopt;
      }
    }
  }
  if (!pid) {
    return std::nullopt;
  }
  auto env = base::Environment::Create();
  const auto runtime_root = NativeRuntimeRoot(
      facts.config,
      RuntimeRootDir(
          [&env](std::string_view key) {
            return env->GetVar(std::string(key));
          },
          facts.config, facts.home, SupportDirectory(facts.home)));
  if (!runtime_root.IsAbsolute()) {
    return std::nullopt;
  }
  const auto pid_arg = base::NumberToString(pid);
  const auto identity = RunTool(
      executable, {"client", "tray-identity", runtime_root.value(), pid_arg},
      base::Seconds(5));
  if (!identity.success()) {
    return std::nullopt;
  }
  const auto response =
      base::JSONReader::ReadDict(identity.out, base::JSON_PARSE_RFC);
  const auto* owner = response ? response->FindString("owner") : nullptr;
  if (!owner || !base::Uuid::ParseLowercase(*owner).is_valid()) {
    return std::nullopt;
  }
  return NativeTrayTarget{executable, runtime_root, pid_arg, *owner};
}

// Runs only on a blocking worker. The installed client verifies the socket's
// peer PID and binary; a stale or unrecognised response is unknown, not Ready.
std::string FeedRecoveryNow(std::optional<std::string> generation) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const RuntimeFacts facts = ReadRuntimeFacts();
  if (!facts.config_loads || IsRemoteEngine(facts.config) ||
      facts.placement() != Placement::kNative) {
    return {};
  }
  const auto target = OwnedNativeSupervisor(facts);
  if (!target) {
    return {};
  }
  std::vector<std::string> args = {"client",
                                   generation ? "feed-retry" : "feed-status",
                                   target->runtime_root.value(), target->pid};
  if (generation) {
    args.push_back(*generation);
  }
  const auto result = RunTool(target->executable, args, base::Seconds(8));
  if (!result.success()) {
    return {};
  }
  auto parsed = base::JSONReader::ReadDict(result.out, base::JSON_PARSE_RFC);
  if (!parsed) {
    return {};
  }
  if (generation) {
    return parsed->FindBool("accepted") == true ? "true" : "";
  }
  const auto* state = parsed->FindString("state");
  const auto* current = parsed->FindString("generation");
  if (parsed->FindInt("version") != 1 || !state || !current ||
      current->empty() || current->size() > 128 ||
      (*state != "unknown" && *state != "starting" && *state != "alive" &&
       *state != "recovering" && *state != "exhausted" &&
       *state != "stopped")) {
    return {};
  }
  base::DictValue safe;
  safe.Set("state", *state);
  safe.Set("generation", *current);
  return base::WriteJson(safe).value_or(std::string());
}

bool IsTrayContainerName(std::string_view name) {
  return !name.empty() && base::IsAsciiAlphaNumeric(name.front()) &&
         std::ranges::all_of(name, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '_' || c == '-' ||
                  c == '.';
         });
}

std::optional<std::string> OwnedRunningContainer(ContainerCli& cli,
                                                 const RuntimeFacts& facts) {
  auto name = facts.config.container_name;
  // Apple Container currently addresses exec by mutable name. Enable backend
  // commands only when the tool can target the admitted immutable container.
  if (cli.tool() != ContainerTool::kDocker || !facts.config_loads ||
      !facts.config_file_exists || !IsTrayContainerName(name)) {
    return std::nullopt;
  }
  const auto result = cli.Run(
      {"container", "inspect", "--format", "{{.Id}}|{{.State.Status}}", name},
      kInspectTimeout);
  const auto state = base::TrimWhitespaceASCII(result.out, base::TRIM_ALL);
  constexpr std::string_view kRunning = "|running";
  if (!result.success() || !state.ends_with(kRunning)) {
    return std::nullopt;
  }
  const auto id = state.substr(0, state.size() - kRunning.size());
  if (id.size() != 64 || !std::ranges::all_of(id, base::IsHexDigit<char>)) {
    return std::nullopt;
  }
  name = std::string(id);
  if (ManagedContainerDataMount(
          cli, name, ManagedContainerDataDir(facts.config, facts.home)) !=
      DataMountCheck::kMatches) {
    return std::nullopt;
  }
  return name;
}

std::optional<base::DictValue> ParseSupervisorReply(const ToolResult& result) {
  if (!result.success()) {
    return std::nullopt;
  }
  auto output = base::TrimWhitespaceASCII(result.out, base::TRIM_ALL);
  if (output.starts_with("Response:")) {
    output.remove_prefix(std::string_view("Response:").size());
  }
  auto reply = base::JSONReader::ReadDict(output, base::JSON_PARSE_RFC);
  return reply && reply->FindBool("success") == true ? std::move(reply)
                                                     : std::nullopt;
}

Reply RunBackendServiceNow(
    RuntimeLifecycleService::BackendServiceAction action) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const RuntimeFacts facts = ReadRuntimeFacts();
  const auto support = SupportDirectory(facts.home);
  if (!BrowserOwnsRuntimeLifecycle(support)) {
    return Reply(base::unexpected(kNotOwnerText));
  }
  if (!facts.config_loads || IsRemoteEngine(facts.config)) {
    return Reply(base::unexpected(kNoRuntime));
  }
  const bool restart =
      action == RuntimeLifecycleService::BackendServiceAction::kRestart;
  ToolResult result;
  std::optional<std::string> expected_owner;
  if (facts.placement() == Placement::kNative) {
    auto target = OwnedNativeSupervisor(facts);
    if (!target || !BrowserOwnsRuntimeLifecycle(support)) {
      return Reply(base::unexpected(kNoRuntime));
    }
    result = RunTool(
        target->executable,
        {"client", restart ? "tray-restart-magician" : "tray-stop-magician",
         target->runtime_root.value(), target->pid, target->owner},
        kSupervisorClientTimeout);
    expected_owner = std::move(target->owner);
  } else if (facts.placement() == Placement::kContainer) {
    const auto tool = DetectContainerTool();
    SystemContainerCli cli(tool, ResolveToolProgram(tool));
    const auto target = OwnedRunningContainer(cli, facts);
    if (!target || !BrowserOwnsRuntimeLifecycle(support)) {
      return Reply(base::unexpected(kNoRuntime));
    }
    result = cli.Run({"exec", *target, "/app/magic-supervisor", "client",
                      restart ? "restart-magician" : "stop-magician"},
                     kSupervisorClientTimeout);
  } else {
    return Reply(base::unexpected(kNoRuntime));
  }

  // A fresh status read cannot prove an earlier stop. The supervisor must
  // acknowledge the operation, otherwise report that its outcome is unknown.
  if (const auto reply = ParseSupervisorReply(result)) {
    const auto* owner = reply->FindString("owner");
    if (!expected_owner || (owner && *owner == *expected_owner)) {
      return Reply(base::Value());
    }
  }
  return Reply(
      base::unexpected("Magician backend operation was not confirmed."));
}

// What get_status reads, on its own pool task.
struct StatusFacts {
  RuntimeFacts facts;
  // Unset when Tauri would have no container runtime: not the container
  // placement, or no magician.toml yet.
  std::optional<ContainerTool> tool;
  // The inspect, and for a running container whether its record is
  // exposed on the network (self c1-1530 r2 m2) and whether 127.0.0.1 is
  // taken beside it (self c1-2050 r1 m1).
  ManagedContainerStatus container;
  bool include_tray = false;
  bool tray_lifecycle_available = false;
  bool tray_backend_available = false;
};

// On a ThreadPool task (MayBlock), never the UI thread: the inspects, and
// the in-process 127.0.0.1 probe.
StatusFacts ReadStatusFacts(bool include_tray) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  StatusFacts status;
  status.facts = ReadRuntimeFacts();
  status.include_tray = include_tray;
  const bool owns =
      include_tray && status.facts.config_loads &&
      !IsRemoteEngine(status.facts.config) &&
      BrowserOwnsRuntimeLifecycle(SupportDirectory(status.facts.home));
  if (status.facts.placement() == Placement::kNative) {
    status.tray_lifecycle_available = owns;
    status.tray_backend_available =
        owns && OwnedNativeSupervisor(status.facts).has_value();
    return status;
  }
  if (status.facts.placement() != Placement::kContainer ||
      !status.facts.config_file_exists) {
    return status;
  }
  const ContainerTool tool = DetectContainerTool();
  status.tool = tool;
  const auto program = ResolveToolProgram(tool);
  SystemContainerCli cli(tool, program);
  SystemPortOps ports;
  status.container =
      ReadManagedContainerStatus(cli, status.facts.config, ports);
  status.tray_lifecycle_available = owns && !program.empty();
  status.tray_backend_available =
      status.tray_lifecycle_available &&
      status.container.status == ContainerStatus::kRunning &&
      OwnedRunningContainer(cli, status.facts).has_value();
  return status;
}

base::Value StatusReply(base::DictValue status, const StatusFacts& facts) {
  if (facts.include_tray) {
    status.Set("tray_lifecycle_available", facts.tray_lifecycle_available);
    status.Set("tray_backend_available", facts.tray_backend_available);
    status.Set("tray_remote_engine", IsRemoteEngine(facts.facts.config));
  }
  return base::Value(std::move(status));
}

void OnHealth(StatusFacts status,
              ReplyCallback callback,
              std::vector<std::pair<int, bool>> results) {
  bool magician_healthy = false;
  bool magicutor_healthy = false;
  for (const auto& [index, healthy] : results) {
    if (index == 0) {
      magician_healthy = healthy;
    } else {
      magicutor_healthy = healthy;
    }
  }
  std::move(callback).Run(
      Reply(StatusReply(StatusFor(status.facts.placement(), status.facts.config,
                                  magician_healthy, magicutor_healthy),
                        status)));
}

void OnStatusFacts(scoped_refptr<network::SharedURLLoaderFactory> factory,
                   ReplyCallback callback,
                   StatusFacts status) {
  if (status.facts.placement() == Placement::kContainer) {
    std::move(callback).Run(Reply(StatusReply(
        ContainerStatusFor(status.tool, status.container, status.facts.config),
        status)));
    return;
  }
  const GURL magician = MagicianHealthUrl(status.facts.config);
  const GURL magicutor = MagicutorHealthUrl(status.facts.config);
  // Both checks run at once, as check_local_services joins them.
  const auto barrier = base::BarrierCallback<std::pair<int, bool>>(
      2, base::BindOnce(&OnHealth, std::move(status), std::move(callback)));
  ProbeHealth(factory.get(), magician,
              base::BindOnce(
                  [](base::RepeatingCallback<void(std::pair<int, bool>)> done,
                     bool healthy) { done.Run({0, healthy}); },
                  barrier));
  ProbeHealth(factory.get(), magicutor,
              base::BindOnce(
                  [](base::RepeatingCallback<void(std::pair<int, bool>)> done,
                     bool healthy) { done.Run({1, healthy}); },
                  barrier));
}

// check_ports (commands.rs:1622-1631): the configured host ports, each
// where it is published.
PortConflicts CheckPortsNow() {
  const RuntimeFacts facts = ReadRuntimeFacts();
  SystemPortOps ports;
  return ports.Check(ContainerPublishes(facts.config));
}

void ReplyWithPortCheck(ReplyCallback callback, PortConflicts conflicts) {
  Reply reply(base::Value(PortCheckToValue(conflicts)));
  reply.port_check = std::move(conflicts);
  std::move(callback).Run(std::move(reply));
}

Reply FromLaunchAgent(LaunchAgentResult result) {
  if (!result.has_value()) {
    return Reply(base::unexpected(std::move(result.error())));
  }
  // Tauri's Ok(()) reaches the page as null.
  return Reply(base::Value());
}

Reply FromContainer(ContainerResult result) {
  if (!result.has_value()) {
    return Reply(base::unexpected(std::move(result.error())));
  }
  return Reply(base::Value());
}

Reply RunNativeCommand(LifecycleCommand command, const base::FilePath& home) {
  SystemLaunchctlRunner runner;
  const uid_t uid = geteuid();
  switch (command) {
    case LifecycleCommand::kStartContainer:
      return FromLaunchAgent(
          EnsureServiceStarted(runner, uid, LaunchAgentPlistPath(home)));
    case LifecycleCommand::kStopContainer:
      return FromLaunchAgent(StopService(runner, uid));
    case LifecycleCommand::kRestartContainer:
      return FromLaunchAgent(RestartService(runner, uid));
    case LifecycleCommand::kGetStatus:
    case LifecycleCommand::kCheckPorts:
    case LifecycleCommand::kFreePorts:
    case LifecycleCommand::kGetSetupOptions:
    case LifecycleCommand::kApplySetupSelection:
    case LifecycleCommand::kApproveSetup:
    case LifecycleCommand::kFinishSetup:
    case LifecycleCommand::kActivateOnboarding:
    case LifecycleCommand::kCheckForUpdates:
    case LifecycleCommand::kPerformAppUpdate:
    case LifecycleCommand::kRestartWithNewConfig:
    case LifecycleCommand::kRecreateLoopback:
    case LifecycleCommand::kUninstall:
    case LifecycleCommand::kGetUninstallDataPaths:
    case LifecycleCommand::kGetEnvironmentSnapshot:
    case LifecycleCommand::kSaveEnvironmentValue:
    case LifecycleCommand::kPerformUpdate:
      break;
  }
  NOTREACHED();
}

// The credential broker the runtime's LAN owner check uses
// (LanOwnerRefusal): the same in-process HandleCredentialPayload as X1's Run
// setup surface (settings_ui_service.cc), with the login keychain's stored
// engine session and the URL session transport. Blocking; only on the
// lifecycle sequence, and only for a LAN share.
std::optional<std::string> BrokerCredentialPayload(std::string payload) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (payload.empty()) {
    return std::nullopt;
  }
  std::unique_ptr<credential::SessionSource> sessions =
      credential::CreateLoginKeychain();
  std::unique_ptr<credential::FetchTransport> transport =
      credential::CreateUrlSessionTransport();
  std::unique_ptr<credential::TccStatusSource> tcc =
      credential::CreateMacTccStatus();
  if (!sessions || !transport || !tcc) {
    return std::nullopt;
  }
  return credential::HandleCredentialPayload(payload, *sessions, *transport,
                                             *tcc);
}

CredentialBroker SystemCredentialBroker() {
  return base::BindRepeating(&BrokerCredentialPayload);
}

// A start or recreate, with Tauri's `port-conflict` when it carries one.
Reply FromContainerStart(ContainerStartResult start) {
  Reply reply = FromContainer(std::move(start.result));
  if (start.port_conflict) {
    reply.port_check = std::move(start.port_conflict);
    reply.emit_port_conflict = true;
  }
  return reply;
}

Reply RunContainerCommand(LifecycleCommand command, const RuntimeFacts& facts) {
  const RuntimeConfig& config = facts.config;
  const base::FilePath& home = facts.home;
  const ContainerTool tool = DetectContainerTool();
  const base::FilePath program = ResolveToolProgram(tool);
  SystemContainerCli cli(tool, program);
  switch (command) {
    case LifecycleCommand::kStartContainer: {
      // A missing container is created after the pre-flight (P2-02 slice
      // 4b), with magician.toml's [api_keys] in a private env-file only.
      SystemPortOps ports;
      return FromContainerStart(
          StartContainer(cli, config, ports, [&]() -> ContainerResult {
            base::expected<ManagedContainerKeys, std::string> keys =
                ReadManagedContainerKeys(home);
            if (!keys.has_value()) {
              return base::unexpected(std::move(keys.error()));
            }
            return CreateManagedContainer(cli, program, config, home, *keys);
          }));
    }
    case LifecycleCommand::kStopContainer:
      return FromContainer(StopContainer(cli, config.container_name));
    case LifecycleCommand::kRestartContainer: {
      // Stop, then the port pre-flight, then start (C1 12:25).
      SystemPortOps ports;
      return FromContainer(RestartContainer(cli, config, ports));
    }
    case LifecycleCommand::kRecreateLoopback:
      // "Recreate on this Mac only (loopback)" (C1, 2 Dec 20:50), only on
      // the user's click. restart_with_new_config's recreate with
      // magician.toml as it is: the whole create staged, the env-file
      // written and checked, before the old container is stopped and
      // removed; then the port pre-flight and `run`, whose `-p` puts both
      // ports on 127.0.0.1 (ContainerPublishes). Keyed failures are fixed
      // texts, and a held port reports `port-conflict` as a start does.
      // First, under this same lease, the precondition (self c1-2050 r1
      // m5): magician.toml loads, and the managed container runs with a
      // record exposed on the network. Otherwise a fixed text, and nothing
      // is touched.
      if (std::optional<std::string> refusal =
              RecreateLoopbackRefusal(cli, config, facts.config_loads)) {
        return Reply(base::unexpected(std::move(*refusal)));
      }
      // With the LAN opt-in on, the recreate keeps Magician shared: a
      // recreate to shared needs the owner read too (C1, 3 Dec), and the
      // read's bearer goes to 127.0.0.1 only when our container answers
      // there (C2 re-check N-5).
      if (config.expose_lan) {
        // The recreate mounts magician.toml's folder: the running server
        // must already mount it, before the owner read or any bearer, or a
        // Tauri Settings move would share the new folder on the old
        // server's owner read (C1, 3 Dec 06:10, S-10).
        if (std::optional<std::string> refusal = ShareDataMountRefusal(
                cli, config.container_name,
                ManagedContainerDataDir(config, home))) {
          return Reply(base::unexpected(std::move(*refusal)));
        }
        // A record refusal here gives C1's way out, never "restart": that
        // is this recreate (C2 swap r1 I-1).
        SystemPortOps ports;
        if (std::optional<std::string> refusal = OwnerReadLoopbackRefusal(
                cli, config, ports, OwnerReadSite::kRecreateLoopback)) {
          return Reply(base::unexpected(std::move(*refusal)));
        }
        if (std::optional<std::string> refusal =
                LanOwnerRefusal(config, SystemCredentialBroker())) {
          return Reply(base::unexpected(std::move(*refusal)));
        }
      }
      return FromContainerStart(
          RecreateManagedContainer(cli, program, config, home));
    case LifecycleCommand::kGetStatus:
    case LifecycleCommand::kCheckPorts:
    case LifecycleCommand::kFreePorts:
    case LifecycleCommand::kGetSetupOptions:
    case LifecycleCommand::kApplySetupSelection:
    case LifecycleCommand::kApproveSetup:
    case LifecycleCommand::kFinishSetup:
    case LifecycleCommand::kActivateOnboarding:
    case LifecycleCommand::kCheckForUpdates:
    case LifecycleCommand::kPerformAppUpdate:
    case LifecycleCommand::kRestartWithNewConfig:
    case LifecycleCommand::kUninstall:
    case LifecycleCommand::kGetUninstallDataPaths:
    case LifecycleCommand::kGetEnvironmentSnapshot:
    case LifecycleCommand::kSaveEnvironmentValue:
    case LifecycleCommand::kPerformUpdate:
      break;
  }
  NOTREACHED();
}

// activate_onboarding's restart half (onboarding/bootstrap.rs:276-300):
// the backend managed_backend picks. The engine GET, authority checks and
// checkpoint before it are not ported (impl-C2-p2-02-s4.md).
Reply RunActivationRestart(const RuntimeFacts& facts) {
  SystemLaunchctlRunner launchctl;
  std::optional<SystemContainerCli> cli;
  if (HasContainerRuntime(facts.config, facts.config_file_exists,
                          facts.env_manage)) {
    const ContainerTool tool = DetectContainerTool();
    cli.emplace(tool, ResolveToolProgram(tool));
  }
  SystemPortOps ports;
  return FromContainer(RestartForActivation(
      ManagedBackendFor(facts.config, facts.installed_by_desktop), launchctl,
      geteuid(), LaunchAgentPlistPath(facts.home), cli ? &*cli : nullptr,
      facts.config, ports));
}

// As SaveSelectedConfig words a failed magician.toml save.
Reply SaveFailure(settings::DocumentError error) {
  return Reply(base::unexpected(base::StrCat(
      {"Could not save magician.toml: ", settings::DocumentErrorText(error)})));
}

// restart_with_new_config (commands.rs:1142-1253) after DecideInvoke, on
// the lifecycle sequence. The shortcut, gesture, orb and launch-at-login
// apply (:1183-1219) is band 5 and Q3, so it is not ported: those fields
// are saved as sent, and Magican Desktop applies them when it next loads
// magician.toml.
Reply RestartWithNewConfigNow(const DesktopConfig& config) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const RuntimeFacts facts = ReadRuntimeFacts();
  const base::FilePath support = SupportDirectory(facts.home);
  if (!BrowserOwnsRuntimeLifecycle(support)) {
    return Reply(base::unexpected(kNotOwnerText));
  }
  if (std::optional<std::string> error = DesktopConfigError(config)) {
    return Reply(base::unexpected(std::move(*error)));
  }
  // network.expose_lan is kept from the file (desktop_config.h), so with it
  // on the recreate below makes a container shared on the network: the
  // owner read first, before anything is saved, with C1's 04:05 text (C1,
  // 3 Dec). Not when the data folder changes: a new folder is a new,
  // ownerless server, so sharing is reset to off below instead (C1, 3 Dec,
  // C2 re-check N-1). The read runs outside the lock (N-6).
  // Tauri recreates whenever it holds a container runtime (:1871-1928),
  // native install or not: HasContainerRuntime, the rule activation and
  // check_for_updates use (self r1 m1), on the configuration read before
  // the save, as Tauri picked its runtime at launch (main.rs:860-890).
  const bool recreates = HasContainerRuntime(
      facts.config, facts.config_file_exists, facts.env_manage);
  // Effective data folders, not raw roots: an empty root is the default
  // folder (Opus r2 I-2).
  const auto data_folder = [&facts](const RuntimeConfig& folder_of) {
    return ManagedContainerDataDir(folder_of, facts.home);
  };
  RuntimeConfig moved_to = facts.config;
  moved_to.runtime_root = config.runtime_root.value_or(std::string());
  const bool keeps_sharing =
      facts.config.expose_lan &&
      SameServerIdentity(facts.config, moved_to, data_folder);
  bool owner_checked = false;
  if (keeps_sharing && recreates) {
    const ContainerTool tool = DetectContainerTool();
    SystemContainerCli cli(tool, ResolveToolProgram(tool));
    // The running server must mount the folder that stays shared, before
    // any owner read or bearer (C1, 3 Dec 06:10, S-10). There is no running
    // inspect here: a missing container reads as unknown and is refused.
    if (std::optional<std::string> refusal = ShareDataMountRefusal(
            cli, facts.config.container_name, data_folder(moved_to))) {
      return Reply(base::unexpected(std::move(*refusal)));
    }
    // A record refusal here gives C1's way out, never "restart with the new
    // config": that is this save (C2 swap r1 I-1).
    SystemPortOps ports;
    if (std::optional<std::string> refusal = OwnerReadLoopbackRefusal(
            cli, facts.config, ports, OwnerReadSite::kRestartWithNewConfig)) {
      return Reply(base::unexpected(std::move(*refusal)));
    }
    if (std::optional<std::string> refusal =
            LanOwnerRefusal(facts.config, SystemCredentialBroker(),
                            kLanRestartNeedsOwnerText)) {
      return Reply(base::unexpected(std::move(*refusal)));
    }
    owner_checked = true;
  }
  const Placement placement = facts.placement();
  const base::FilePath path = settings::ConfigPathForHome(facts.home, "macos");
  if (path.empty()) {
    return Reply(base::unexpected("Could not locate magician.toml"));
  }
  bool engine_changed = false;
  std::string next_engine;
  RuntimeConfig next_config;
  {
    // G2's band-1 writer, under the lock the settings socket holds. It
    // keeps the file's [api_keys], as Tauri keeps its own (:1161-1164).
    base::AutoLock lock(settings::ConfigFileLock());
    const base::expected<std::string, settings::DocumentError> current =
        settings::ReadConfigFile(path);
    if (!current.has_value()) {
      return SaveFailure(current.error());
    }
    std::string document = DesktopConfigDocument(config, *current);
    // A new data folder starts on this Mac only, whatever the file said
    // (C2 re-check N-1): the new server has no owner yet.
    if (ParseRuntimeConfig(document).expose_lan &&
        !SameServerIdentity(ParseRuntimeConfig(*current),
                            ParseRuntimeConfig(document), data_folder)) {
      const settings::SettingsFieldEdit sharing_off[] = {
          {"network", "expose_lan", true, ""}};
      base::expected<std::string, settings::DocumentError> off =
          settings::EditSettingsFields(document, sharing_off);
      if (!off.has_value()) {
        return SaveFailure(off.error());
      }
      document = std::move(*off);
    }
    // Parsed after the reset: the probe and the recreate below use the
    // configuration that is saved.
    next_config = ParseRuntimeConfig(document);
    // The file turned sharing on after the owner read was skipped (setup,
    // under this same lock, in between): refused, nothing saved (N-6).
    if (next_config.expose_lan && recreates && !owner_checked) {
      return Reply(base::unexpected(std::string(kLanRestartNeedsOwnerText)));
    }
    // A port of the new configuration the probe cannot check (C1, 3 Dec
    // 00:05) would make the recreate below refuse after the save: it is
    // refused before magician.toml is saved, with the recreate's text, so
    // nothing changes (X3 x3fix-eacces r1 m1). No settle: the container
    // may hold the ports.
    if (recreates) {
      SystemPortOps ports;
      if (const std::optional<uint16_t> unknown =
              ports.FirstUnknown(ContainerPublishes(next_config))) {
        return Reply(base::unexpected(CantCheckPortError(*unknown)));
      }
    }
    const base::expected<settings::DocumentResult, settings::DocumentError>
        saved = settings::SetDocumentLocked(path, document,
                                            settings::InstalledSpeechHelper());
    if (!saved.has_value()) {
      return SaveFailure(saved.error());
    }
    engine_changed = EngineChangedBetween(*current, document);
    next_engine = EngineBaseUrl(next_config);
  }
  // Only the completion fields of onboarding.json (C1 Q5; :1235-1237).
  if (engine_changed) {
    if (base::expected<void, std::string> marked =
            MarkOnboardingIncomplete(support, next_engine);
        !marked.has_value()) {
      return Reply(base::unexpected(std::move(marked.error())));
    }
  }
  if (recreates) {
    // recreate_container_inner (:1252, :1871-1928) with the saved
    // configuration, after the save as in Tauri (P2-02 slice 4b): the whole
    // create staged, the keys checked and the env-file written and checked
    // included, before anything changes (X1 r2 I2); then stop, remove, the
    // port pre-flight and `run`, with [api_keys] in a private env-file only.
    const ContainerTool tool = DetectContainerTool();
    const base::FilePath program = ResolveToolProgram(tool);
    SystemContainerCli cli(tool, program);
    return FromContainerStart(
        RecreateManagedContainer(cli, program, next_config, facts.home));
  }
  if (placement == Placement::kNative) {
    // The browser's recreate for the native backend: a restart, so it reads
    // the saved file. Tauri has no runtime here and answers "No runtime
    // available" after saving (impl-C2-p2-02-s4.md, deviation 6).
    //
    // As activation's native restart (bootstrap.rs:284-287; self r1 m2):
    // EnsureServiceStarted enables the service and starts it, and when it
    // is not loaded (after stop_container's bootout) bootstraps the
    // installed plist first. Then kickstart -k. Neither rewrites the plist,
    // whose MAGICIAN_ROOT_DIR and --config hold the runtime root setup
    // rendered, so a changed data folder reaches the native backend only
    // when setup runs again, as with Tauri's activation.
    SystemLaunchctlRunner launchctl;
    const uid_t uid = geteuid();
    if (LaunchAgentResult started = EnsureServiceStarted(
            launchctl, uid, LaunchAgentPlistPath(facts.home));
        !started.has_value()) {
      return FromLaunchAgent(std::move(started));
    }
    return FromLaunchAgent(RestartService(launchctl, uid));
  }
  // Tauri picks no runtime for an unmanaged stack (main.rs:860-881), or
  // before its first run, so its recreate answers this after the save
  // (commands.rs:1924-1926).
  return Reply(base::unexpected(kNoRuntime));
}

// check_for_updates' blocking half (commands.rs:1930-1942,
// updater.rs:37-40): whether Tauri would hold a container runtime, and the
// local digests. The remote one comes from the registry for both runtimes
// (self r1 I2). Every failure is none, as Tauri's unwrap_or_default.
struct UpdateFacts {
  bool has_runtime = false;
  // The image update's one rule refused (image_update.h): the answer has no
  // container_update, and no registry is asked. For no runtime the check
  // still answers its own error (`has_runtime`).
  bool refused = false;
  std::string image;
  // Docker: every RepoDigests digest of the configured repository (self r2
  // m1). Apple Container: extract_digest's one.
  std::vector<std::string> local_digests;
};

std::vector<std::string> ReadLocalUpdateDigests(ContainerCli& cli,
                                                std::string_view image) {
  if (cli.tool() == ContainerTool::kDocker) {
    // Compare against the registry index digest for the configured repository.
    const auto local = cli.Run(DockerImageDigestArgs(image), kInspectTimeout);
    return local.success() ? DockerLocalDigests(local.out, image)
                           : std::vector<std::string>();
  }
  const auto local = cli.Run(AppleImageInspectArgs(image), kInspectTimeout);
  if (local.success()) {
    if (auto digest = AppleImageDigest(local.out)) {
      return {std::move(*digest)};
    }
  }
  return {};
}

UpdateFacts ReadUpdateFacts() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  UpdateFacts update;
  const RuntimeFacts facts = ReadRuntimeFacts();
  update.has_runtime = HasContainerRuntime(
      facts.config, facts.config_file_exists, facts.env_manage);
  // The rule the apply reads too (R1 design, section 4): Tauri's check
  // wanted a container that runs the configured image, and answered none
  // for a missing container, a pinned image or another one (updater.rs:84-92).
  ImageUpdateSubject subject;
  subject.has_runtime = update.has_runtime;
  subject.config_loads = facts.config_loads;
  subject.configured_image = facts.config.container_image;
  update.image = facts.config.container_image;
  update.refused = ImageUpdateFactsRefusal(subject.has_runtime,
                                           subject.config_loads) !=
                   ImageUpdateRefusal::kNone;
  if (update.refused) {
    // No CLI runs for what the two facts refuse.
    return update;
  }
  const ContainerTool tool = DetectContainerTool();
  SystemContainerCli cli(tool, ResolveToolProgram(tool));
  // An inspect that cannot run is a refusal too, as Tauri's `.ok()?` is.
  update.refused = true;
  if (const base::expected<ContainerRecord, std::string> record =
          ReadContainerRecord(cli, facts.config.container_name);
      record.has_value()) {
    subject.has_container = record->status != ContainerStatus::kNotFound;
    subject.recorded_image = record->image;
    update.refused =
        ImageUpdateRefusalFor(subject) != ImageUpdateRefusal::kNone;
  }
  if (update.refused) {
    return update;
  }
  update.local_digests = ReadLocalUpdateDigests(cli, update.image);
  return update;
}

using UpdateFactsCallback =
    base::OnceCallback<void(bool, bool, std::string, std::vector<std::string>)>;

void UnpackUpdateFacts(UpdateFactsCallback next, UpdateFacts facts) {
  std::move(next).Run(facts.has_runtime, facts.refused, std::move(facts.image),
                      std::move(facts.local_digests));
}

// perform_update's image half (updater.rs:111-167; "container", and "all"
// before its app half), on the lifecycle sequence once the lease is held:
// the owner marker, then the one refusal rule, then with network.expose_lan
// on the gates recreate_loopback passes, then replace and verify the backend.
// Admission refusals leave the image and container alone.
ContainerResult RunImageUpdate(std::optional<ContainerUpdateOffer> offer,
                               ContainerUpdateSource source,
                               base::ScopedFD lease) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  DCHECK(lease.is_valid());
  const RuntimeFacts facts = ReadRuntimeFacts();
  if (!BrowserOwnsRuntimeLifecycle(SupportDirectory(facts.home))) {
    return base::unexpected(std::string(kNotOwnerText));
  }
  if (source == ContainerUpdateSource::kScheduled &&
      (!facts.config_loads || facts.config.expose_lan || !facts.updates ||
       !facts.updates->auto_check || !facts.updates->auto_update_container)) {
    return base::unexpected(std::string("Automatic backend updates are off."));
  }
  if (offer && offer->image != facts.config.container_image) {
    return base::unexpected(std::string("The backend update offer changed."));
  }
  // The two facts of the rule that need no CLI come first, so one of them
  // refuses before any inspect runs (image_update.h).
  ImageUpdateSubject subject;
  subject.has_runtime = HasContainerRuntime(
      facts.config, facts.config_file_exists, facts.env_manage);
  subject.config_loads = facts.config_loads;
  subject.configured_image = facts.config.container_image;
  if (ImageUpdateRefusal refusal = ImageUpdateFactsRefusal(
          subject.has_runtime, subject.config_loads);
      refusal != ImageUpdateRefusal::kNone) {
    return base::unexpected(std::string(ImageUpdateRefusalText(refusal)));
  }
  const ContainerTool tool = DetectContainerTool();
  const base::FilePath program = ResolveToolProgram(tool);
  SystemContainerCli cli(tool, program);
  const base::expected<ContainerRecord, std::string> previous =
      ReadContainerRecord(cli, facts.config.container_name);
  if (!previous.has_value()) {
    return base::unexpected(previous.error());
  }
  subject.has_container = previous->status != ContainerStatus::kNotFound;
  subject.recorded_image = previous->image;
  if (ImageUpdateRefusal refusal = ImageUpdateRefusalFor(subject);
      refusal != ImageUpdateRefusal::kNone) {
    return base::unexpected(std::string(ImageUpdateRefusalText(refusal)));
  }
  if (offer) {
    const auto local = ReadLocalUpdateDigests(cli, offer->image);
    if (LocalDigestFor(local, offer->remote_digest) != offer->current_digest) {
      return base::unexpected(std::string("The backend update offer changed."));
    }
  }
  // With the LAN opt-in on the update recreates a container shared on the
  // network, so it passes the gates recreate_loopback passes (R1 design,
  // section 4): the running server mounts the folder that stays shared, the
  // owner read may go to 127.0.0.1, and the owner agrees.
  if (facts.config.expose_lan) {
    SystemPortOps ports;
    if (std::optional<std::string> refusal = ShareDataMountRefusal(
            cli, facts.config.container_name,
            ManagedContainerDataDir(facts.config, facts.home))) {
      return base::unexpected(std::move(*refusal));
    }
    if (std::optional<std::string> refusal = OwnerReadLoopbackRefusal(
            cli, facts.config, ports, OwnerReadSite::kContainerUpdate)) {
      return base::unexpected(std::move(*refusal));
    }
    if (std::optional<std::string> refusal =
            LanOwnerRefusal(facts.config, SystemCredentialBroker())) {
      return base::unexpected(std::move(*refusal));
    }
  }
  return RunManagedContainerUpdate(
      cli, program, facts.config, facts.home, *previous,
      offer ? std::string_view(offer->remote_digest) : std::string_view());
}

// The per-user lease for one mutation (X1 r1 I3), on the lifecycle
// sequence. RunCommand and the setup steps still check the marker too.
std::pair<MutationAdmission, base::ScopedFD> TakeLease() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::FilePath support = SupportDirectory(HomeDirectory());
  const bool owner = BrowserOwnsRuntimeLifecycle(support);
  const auto run = GetPrivateRunDirectory().value_or(base::FilePath());
  base::ScopedFD lease;
  const RunLockResult lock =
      owner ? TakeRuntimeLifecycleLease(run, &lease) : RunLockResult::kRefused;
  const MutationAdmission admission = DecideMutation(owner, lock);
  if (admission == MutationAdmission::kRun) {
    // Self r1 I1: an env-file a browser left when it quit or died during a
    // create goes as soon as this process holds the lease, for any
    // mutation, not only before the next create that has keys. Holding the
    // lease, it owns every one, whatever its age (X1 r2 I3); one that
    // cannot be unlinked is retried once the lease is free again.
    if (!SweepStaleContainerEnvFiles(run)) {
      ScheduleContainerEnvSweep(run);
    }
  }
  return {admission, std::move(lease)};
}

// Every state-changing command, on the lifecycle sequence.
Reply RunCommand(LifecycleCommand command, PortConflicts to_free) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const RuntimeFacts facts = ReadRuntimeFacts();
  if (!BrowserOwnsRuntimeLifecycle(SupportDirectory(facts.home))) {
    return Reply(base::unexpected(kNotOwnerText));
  }
  if (command == LifecycleCommand::kFreePorts) {
    // free_ports (commands.rs:1634-1653), with the D6 list. The managed
    // container is asked first: while it runs, or when it cannot be named
    // or asked, nothing is signalled (self c1-1530 r1 I1, X3 P2-02 r5).
    // Every container CLI that resolves is asked, not only the detected
    // runtime's (C1, 3 Dec 03:30; self x3fix-eacces r1 m5).
    const base::FilePath docker_program =
        ResolveGateProgram(ContainerTool::kDocker, facts.home);
    const base::FilePath apple_program =
        ResolveGateProgram(ContainerTool::kAppleContainer, facts.home);
    SystemContainerCli docker(ContainerTool::kDocker, docker_program);
    SystemContainerCli apple(ContainerTool::kAppleContainer, apple_program);
    std::vector<ContainerCli*> clis;
    if (!docker_program.empty()) {
      clis.push_back(&docker);
    }
    if (!apple_program.empty()) {
      clis.push_back(&apple);
    }
    SystemPortOps ports;
    base::expected<std::vector<uint16_t>, std::string> still_blocked =
        FreePortsUnlessContainerRuns(facts, DetectContainerTool(), clis, ports,
                                     to_free);
    if (!still_blocked.has_value()) {
      return Reply(base::unexpected(std::move(still_blocked.error())));
    }
    return Reply(base::Value(PortsToValue(*still_blocked)));
  }
  if (command == LifecycleCommand::kActivateOnboarding) {
    return RunActivationRestart(facts);
  }
  if (command == LifecycleCommand::kRecreateLoopback &&
      facts.placement() != Placement::kContainer) {
    // Only the managed container is recreated: get_status reports none
    // exposed for another placement.
    return Reply(base::unexpected(kNoRuntime));
  }
  switch (facts.placement()) {
    case Placement::kNative:
      return RunNativeCommand(command, facts.home);
    case Placement::kExternal:
      // Tauri picks no container runtime for an unmanaged stack
      // (main.rs:860-881).
      return Reply(base::unexpected(kNoRuntime));
    case Placement::kContainer:
      if (!facts.config_file_exists) {
        return Reply(base::unexpected(kNoRuntime));
      }
      return RunContainerCommand(command, facts);
  }
  NOTREACHED();
}

// uninstall (commands.rs:1545-1553) after DecideInvoke, on the lifecycle
// sequence under the lease: the owner marker, then run_cleanup with the
// container runtime Tauri would hold (main.rs:860-890, HasContainerRuntime).
// The DELETE confirmation and the reviewed data folders are checked inside
// run_cleanup, before its first step (uninstall_runner.h).
Reply UninstallNow(const UninstallRequest& request) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const RuntimeFacts facts = ReadRuntimeFacts();
  if (!BrowserOwnsRuntimeLifecycle(SupportDirectory(facts.home))) {
    return Reply(base::unexpected(kNotOwnerText));
  }
  std::optional<ContainerTool> tool;
  if (HasContainerRuntime(facts.config, facts.config_file_exists,
                          facts.env_manage)) {
    tool = DetectContainerTool();
  }
  SystemUninstallHost host(tool);
  base::expected<std::string, std::string> summary =
      RunUninstall(request, SystemUninstallContext(), host);
  if (!summary.has_value()) {
    return Reply(base::unexpected(std::move(summary.error())));
  }
  // Every mode stops and removes the managed container
  // (UninstallStep::kStopRemoveContainer), so its LAN opt-in ends with it
  // (C2 swap r1 I-2). A failure here is only logged: start refuses to
  // create a missing container that was shared (kSharedContainerMissingError).
  if (base::expected<void, std::string> cleared = ClearSavedLanOptIn();
      !cleared.has_value()) {
    LOG(WARNING) << "Magican: the LAN opt-in was not cleared after uninstall";
  }
  return Reply(base::Value(std::move(*summary)));
}

Reply FromRuntimeDictionary(base::expected<base::DictValue, std::string> value) {
  if (!value.has_value()) {
    return Reply(base::unexpected(std::move(value.error())));
  }
  return Reply(base::Value(std::move(*value)));
}

// get_environment_snapshot (env_file.rs:57-61), on its own pool task: the
// remote-engine refusal, then the snapshot. No child process.
Reply ReadEnvironmentNow() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const RuntimeFacts facts = ReadRuntimeFacts();
  base::expected<ActiveEnvFile, std::string> file =
      ResolveSystemEnvFile(facts.config, facts.home);
  if (!file.has_value()) {
    return Reply(base::unexpected(std::move(file.error())));
  }
  return FromRuntimeDictionary(ReadEnvSnapshot(*file));
}

// save_environment_value (env_file.rs:77-86) after DecideInvoke, on the
// lifecycle sequence under the lease: the owner marker, the remote-engine
// refusal, then the edit. No child process; the values are never logged.
Reply SaveEnvironmentValueNow(const EnvValueEdit& edit) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const RuntimeFacts facts = ReadRuntimeFacts();
  if (!BrowserOwnsRuntimeLifecycle(SupportDirectory(facts.home))) {
    return Reply(base::unexpected(kNotOwnerText));
  }
  base::expected<ActiveEnvFile, std::string> file =
      ResolveSystemEnvFile(facts.config, facts.home);
  if (!file.has_value()) {
    return Reply(base::unexpected(std::move(file.error())));
  }
  return FromRuntimeDictionary(SaveEnvValue(*file, edit));
}

// get_uninstall_data_paths (commands.rs:1545-1547), on its own pool task: a
// read of the manifest and the data folders (uninstall_runner.h). No child
// process, and nothing is stopped, removed or written.
Reply ReadUninstallDataPathsNow() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  base::expected<std::vector<std::string>, std::string> paths =
      UninstallDataPaths(SystemUninstallContext());
  if (!paths.has_value()) {
    return Reply(base::unexpected(std::move(paths.error())));
  }
  base::ListValue list;
  for (const std::string& path : *paths) {
    list.Append(path);
  }
  return Reply(base::Value(std::move(list)));
}

}  // namespace

RuntimeLifecycleService::Reply::Reply() = default;
RuntimeLifecycleService::Reply::Reply(Result result)
    : result(std::move(result)) {}
RuntimeLifecycleService::Reply::Reply(Reply&&) = default;
RuntimeLifecycleService::Reply& RuntimeLifecycleService::Reply::operator=(
    Reply&&) = default;
RuntimeLifecycleService::Reply::~Reply() = default;

RuntimeLifecycleService::Reply RuntimeLifecycleService::Reply::Clone() const {
  Reply copy(result.has_value() ? Result(result->Clone())
                                : Result(base::unexpected(result.error())));
  copy.port_check = port_check;
  copy.emit_port_conflict = emit_port_conflict;
  return copy;
}

// static
RuntimeLifecycleService& RuntimeLifecycleService::GetInstance() {
  static base::NoDestructor<RuntimeLifecycleService> instance;
  return *instance;
}

RuntimeLifecycleService::RuntimeLifecycleService()
    : task_runner_(
          base::ThreadPool::CreateSequencedTaskRunner(kBlockingTraits)) {}

RuntimeLifecycleService::~RuntimeLifecycleService() = default;

void RuntimeLifecycleService::Run(
    LifecycleCommand command,
    scoped_refptr<network::SharedURLLoaderFactory> url_loader_factory,
    PortConflicts to_free,
    ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  switch (command) {
    case LifecycleCommand::kGetStatus:
      // One at a time (self r1 m4): a second waits for the first's answer.
      if (!status_reads_.Join(std::move(callback))) {
        return;
      }
      // Off the lifecycle sequence, so a hung command cannot stall it
      // (self r2 m3).
      if (!base::ThreadPool::PostTaskAndReplyWithResult(
              FROM_HERE, kBlockingTraits,
              base::BindOnce(&ReadStatusFacts, /*include_tray=*/false),
              base::BindOnce(
                  &OnStatusFacts, std::move(url_loader_factory),
                  base::BindOnce(&RuntimeLifecycleService::OnStatusRead,
                                 weak_factory_.GetWeakPtr())))) {
        // Only during shutdown.
        status_reads_.Abandon();
      }
      return;
    case LifecycleCommand::kCheckPorts:
      if (!port_check_reads_.Join(std::move(callback))) {
        return;
      }
      if (!base::ThreadPool::PostTaskAndReplyWithResult(
              FROM_HERE, kBlockingTraits, base::BindOnce(&CheckPortsNow),
              base::BindOnce(
                  &ReplyWithPortCheck,
                  base::BindOnce(&RuntimeLifecycleService::OnPortCheckRead,
                                 weak_factory_.GetWeakPtr())))) {
        port_check_reads_.Abandon();
      }
      return;
    case LifecycleCommand::kPerformAppUpdate:
      // No offer is attached to this call. The page uses
      // ApplyOfferedAppUpdate, which refuses a release it did not show.
      // Downloading here would install whatever the feed says now.
      std::move(callback).Run(
          Reply(base::unexpected(std::string(kOfferChanged))));
      return;
    case LifecycleCommand::kCheckForUpdates:
      if (!base::FeatureList::IsEnabled(chrome::features::kMagicanSelfUpdate)) {
        std::move(callback).Run(Reply(base::unexpected(
            std::string("Updates are disabled in this browser."))));
        return;
      }
      if (!update_reads_.Join(std::move(callback))) {
        return;
      }
      if (!base::ThreadPool::PostTaskAndReplyWithResult(
              FROM_HERE, kBlockingTraits, base::BindOnce(&ReadUpdateFacts),
              base::BindOnce(
                  &UnpackUpdateFacts,
                  base::BindOnce(&RuntimeLifecycleService::OnUpdateFacts,
                                 weak_factory_.GetWeakPtr(),
                                 std::move(url_loader_factory))))) {
        update_reads_.Abandon();
      }
      return;
    case LifecycleCommand::kGetUninstallDataPaths:
      GetUninstallDataPaths(std::move(callback));
      return;
    case LifecycleCommand::kGetSetupOptions:
    case LifecycleCommand::kApplySetupSelection:
    case LifecycleCommand::kApproveSetup:
    case LifecycleCommand::kFinishSetup:
    case LifecycleCommand::kRestartWithNewConfig:
    case LifecycleCommand::kUninstall:
    case LifecycleCommand::kGetEnvironmentSnapshot:
    case LifecycleCommand::kSaveEnvironmentValue:
    case LifecycleCommand::kPerformUpdate:
      // RunSetup's, RunRestartWithNewConfig's, Uninstall's,
      // GetEnvironmentSnapshot's, SaveEnvironmentValue's and RunUpdate's.
      std::move(callback).Run(Reply(base::unexpected(kNotAvailable)));
      return;
    case LifecycleCommand::kStartContainer:
    case LifecycleCommand::kStopContainer:
    case LifecycleCommand::kRestartContainer:
    case LifecycleCommand::kFreePorts:
    case LifecycleCommand::kActivateOnboarding:
    case LifecycleCommand::kRecreateLoopback:
      break;
  }
  if (busy_) {
    std::move(callback).Run(Reply(base::unexpected(kBusyText)));
    return;
  }
  busy_ = true;
  RunMutation(
      std::move(callback),
      base::BindOnce(&RuntimeLifecycleService::RunCommandLeased,
                     weak_factory_.GetWeakPtr(), command, std::move(to_free)));
}

void RuntimeLifecycleService::ReadTrayStatus(
    scoped_refptr<network::SharedURLLoaderFactory> factory,
    ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, kBlockingTraits,
      base::BindOnce(&ReadStatusFacts, /*include_tray=*/true),
      base::BindOnce(&OnStatusFacts, std::move(factory), std::move(callback)));
}

void RuntimeLifecycleService::ReadFeedRecovery(
    base::OnceCallback<void(std::string)> callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (feed_status_busy_ || feed_retry_busy_) {
    std::move(callback).Run(std::string());
    return;
  }
  feed_status_busy_ = true;
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, kBlockingTraits,
      base::BindOnce(&FeedRecoveryNow, std::optional<std::string>()),
      base::BindOnce(
          [](base::WeakPtr<RuntimeLifecycleService> self,
             base::OnceCallback<void(std::string)> reply, std::string result) {
            if (!self) {
              return;
            }
            self->feed_status_busy_ = false;
            std::move(reply).Run(std::move(result));
          },
          weak_factory_.GetWeakPtr(), std::move(callback)));
}

void RuntimeLifecycleService::RetryFeedRecovery(
    std::string generation,
    base::OnceCallback<void(bool)> callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (feed_retry_busy_ || generation.empty() || generation.size() > 128 ||
      generation.find('\0') != std::string::npos) {
    std::move(callback).Run(false);
    return;
  }
  feed_retry_busy_ = true;
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, kBlockingTraits,
      base::BindOnce(&FeedRecoveryNow, std::optional<std::string>(generation)),
      base::BindOnce(
          [](base::WeakPtr<RuntimeLifecycleService> self,
             base::OnceCallback<void(bool)> reply, std::string result) {
            if (!self) {
              return;
            }
            self->feed_retry_busy_ = false;
            std::move(reply).Run(result == "true");
          },
          weak_factory_.GetWeakPtr(), std::move(callback)));
}

void RuntimeLifecycleService::RunBackendService(BackendServiceAction action,
                                                ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (busy_) {
    std::move(callback).Run(Reply(base::unexpected(kBusyText)));
    return;
  }
  busy_ = true;
  RunMutation(std::move(callback),
              base::BindOnce(&RuntimeLifecycleService::RunBackendServiceLeased,
                             weak_factory_.GetWeakPtr(), action));
}

void RuntimeLifecycleService::RunBackendServiceLeased(
    BackendServiceAction action,
    ReplyCallback callback) {
  if (!task_runner_->PostTaskAndReplyWithResult(
          FROM_HERE, base::BindOnce(&RunBackendServiceNow, action),
          base::BindOnce(&RuntimeLifecycleService::OnCommandDone,
                         weak_factory_.GetWeakPtr(), std::move(callback)))) {
    EndMutation();
  }
}

void RuntimeLifecycleService::RunCommandLeased(LifecycleCommand command,
                                               PortConflicts to_free,
                                               ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!task_runner_->PostTaskAndReplyWithResult(
          FROM_HERE, base::BindOnce(&RunCommand, command, std::move(to_free)),
          base::BindOnce(&RuntimeLifecycleService::OnCommandDone,
                         weak_factory_.GetWeakPtr(), std::move(callback)))) {
    // Only during shutdown. The callback went with the refused task.
    EndMutation();
  }
}

void RuntimeLifecycleService::RunMutation(ReplyCallback callback,
                                          LeasedWork work) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  DCHECK(busy_);
  DCHECK(!lease_.is_valid());
  if (!task_runner_->PostTaskAndReplyWithResult(
          FROM_HERE, base::BindOnce(&TakeLease),
          base::BindOnce(&RuntimeLifecycleService::OnLeaseTaken,
                         weak_factory_.GetWeakPtr(), std::move(callback),
                         std::move(work)))) {
    // Only during shutdown.
    busy_ = false;
  }
}

void RuntimeLifecycleService::OnLeaseTaken(ReplyCallback callback,
                                           LeasedWork work,
                                           LeaseResult lease) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (lease.first == MutationAdmission::kRun) {
    lease_ = std::move(lease.second);
    std::move(work).Run(std::move(callback));
    return;
  }
  // kBusy: a mutation in another browser process of this user, or the
  // env-file sweep's brief retry, holds the lease. kBusyText then, as for
  // this process's own busy guard (C1 12:25).
  OnCommandDone(
      std::move(callback),
      Reply(base::unexpected(std::string(MutationRefusalText(lease.first)))));
}

void RuntimeLifecycleService::EndMutation() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  busy_ = false;
  if (lease_.is_valid()) {
    // Closing the fd releases the flock. It closes on the sequence, after
    // the mutation's last task there and before the next mutation's
    // TakeLease, which can only be posted after this.
    task_runner_->PostTask(
        FROM_HERE, base::BindOnce([](base::ScopedFD) {}, std::move(lease_)));
  }
}

void RuntimeLifecycleService::OnCommandDone(ReplyCallback callback,
                                            Reply reply) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // Every child is bounded by the watchdog. Only a hung file read on the
  // sequence would keep this from running (self r2 n4).
  EndMutation();
  std::move(callback).Run(std::move(reply));
}

void RuntimeLifecycleService::OnStatusRead(Reply reply) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // Every child and health check is bounded. A hung file read (a stalled
  // home volume) would hold the coalescer, as it holds busy_ (self r2 n4).
  status_reads_.Finish(reply);
}

void RuntimeLifecycleService::OnPortCheckRead(Reply reply) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  port_check_reads_.Finish(reply);
}

void RuntimeLifecycleService::RunRestartWithNewConfig(DesktopConfig config,
                                                      ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (busy_) {
    std::move(callback).Run(Reply(base::unexpected(kBusyText)));
    return;
  }
  busy_ = true;
  RunMutation(
      std::move(callback),
      base::BindOnce(&RuntimeLifecycleService::RunRestartWithNewConfigLeased,
                     weak_factory_.GetWeakPtr(), std::move(config)));
}

void RuntimeLifecycleService::RunRestartWithNewConfigLeased(
    DesktopConfig config,
    ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!task_runner_->PostTaskAndReplyWithResult(
          FROM_HERE,
          base::BindOnce(&RestartWithNewConfigNow, std::move(config)),
          base::BindOnce(&RuntimeLifecycleService::OnCommandDone,
                         weak_factory_.GetWeakPtr(), std::move(callback)))) {
    // Only during shutdown. The callback went with the refused task.
    EndMutation();
  }
}

void RuntimeLifecycleService::Uninstall(UninstallRequest request,
                                        ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (busy_) {
    std::move(callback).Run(Reply(base::unexpected(kBusyText)));
    return;
  }
  busy_ = true;
  RunMutation(std::move(callback),
              base::BindOnce(&RuntimeLifecycleService::UninstallLeased,
                             weak_factory_.GetWeakPtr(),
                             std::move(request)));
}

void RuntimeLifecycleService::UninstallLeased(UninstallRequest request,
                                              ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!task_runner_->PostTaskAndReplyWithResult(
          FROM_HERE, base::BindOnce(&UninstallNow, std::move(request)),
          base::BindOnce(&RuntimeLifecycleService::OnCommandDone,
                         weak_factory_.GetWeakPtr(), std::move(callback)))) {
    // Only during shutdown. The callback went with the refused task.
    EndMutation();
  }
}

void RuntimeLifecycleService::GetUninstallDataPaths(ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!uninstall_path_reads_.Join(std::move(callback))) {
    return;
  }
  // Off the lifecycle sequence, as get_status: a mutation never holds it up.
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, kBlockingTraits,
          base::BindOnce(&ReadUninstallDataPathsNow),
          base::BindOnce(&RuntimeLifecycleService::OnUninstallPathsRead,
                         weak_factory_.GetWeakPtr()))) {
    // Only during shutdown.
    uninstall_path_reads_.Abandon();
  }
}

void RuntimeLifecycleService::OnUninstallPathsRead(Reply reply) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  uninstall_path_reads_.Finish(reply);
}

void RuntimeLifecycleService::GetEnvironmentSnapshot(ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!environment_reads_.Join(std::move(callback))) {
    return;
  }
  // Off the lifecycle sequence, as get_status: a mutation never holds it up.
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, kBlockingTraits, base::BindOnce(&ReadEnvironmentNow),
          base::BindOnce(&RuntimeLifecycleService::OnEnvironmentRead,
                         weak_factory_.GetWeakPtr()))) {
    // Only during shutdown.
    environment_reads_.Abandon();
  }
}

void RuntimeLifecycleService::OnEnvironmentRead(Reply reply) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  environment_reads_.Finish(reply);
}

void RuntimeLifecycleService::SaveEnvironmentValue(EnvValueEdit edit,
                                                   ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (busy_) {
    std::move(callback).Run(Reply(base::unexpected(kBusyText)));
    return;
  }
  busy_ = true;
  RunMutation(
      std::move(callback),
      base::BindOnce(&RuntimeLifecycleService::SaveEnvironmentValueLeased,
                     weak_factory_.GetWeakPtr(), std::move(edit)));
}

void RuntimeLifecycleService::SaveEnvironmentValueLeased(
    EnvValueEdit edit,
    ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!task_runner_->PostTaskAndReplyWithResult(
          FROM_HERE, base::BindOnce(&SaveEnvironmentValueNow, std::move(edit)),
          base::BindOnce(&RuntimeLifecycleService::OnCommandDone,
                         weak_factory_.GetWeakPtr(), std::move(callback)))) {
    // Only during shutdown. The callback went with the refused task.
    EndMutation();
  }
}

void RuntimeLifecycleService::ApplyOfferedAppUpdate(AppUpdateOfferMatch offer,
                                                    Factory factory,
                                                    ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  AppUpdateService::Get().Apply(
      std::move(factory), {},
      base::BindOnce(
          [](ReplyCallback callback, AppUpdateApplyResult result) {
            std::move(callback).Run(AppApplyReply(std::move(result)));
          },
          std::move(callback)),
      /*expected_version=*/{}, std::move(offer));
}

void RuntimeLifecycleService::RunUpdate(
    UpdateType type,
    Factory factory,
    std::optional<AppUpdateOfferMatch> app_offer,
    ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (type != UpdateType::kContainer && !app_offer) {
    std::move(callback).Run(
        Reply(base::unexpected(std::string(kOfferChanged))));
    return;
  }
  if (type == UpdateType::kApp) {
    ApplyOfferedAppUpdate(std::move(*app_offer), std::move(factory),
                          std::move(callback));
    return;
  }
  std::optional<AppUpdateOfferMatch> after_image;
  if (type == UpdateType::kAll) {
    after_image = std::move(app_offer);
  }
  RunContainerUpdate(type, std::move(factory), std::nullopt,
                     ContainerUpdateSource::kManual, std::move(after_image),
                     std::move(callback));
}

void RuntimeLifecycleService::RunOfferedContainerUpdate(
    ContainerUpdateOffer offer,
    ContainerUpdateSource source,
    base::OnceCallback<void(bool)> callback) {
  RunContainerUpdate(UpdateType::kContainer, {}, std::move(offer), source,
                     /*app_offer=*/std::nullopt,
                     base::BindOnce(
                         [](base::OnceCallback<void(bool)> done, Reply reply) {
                           std::move(done).Run(reply.result.has_value());
                         },
                         std::move(callback)));
}

void RuntimeLifecycleService::RunContainerUpdate(
    UpdateType type,
    Factory factory,
    std::optional<ContainerUpdateOffer> offer,
    ContainerUpdateSource source,
    std::optional<AppUpdateOfferMatch> app_offer,
    ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!base::FeatureList::IsEnabled(chrome::features::kMagicanSelfUpdate)) {
    std::move(callback).Run(Reply(base::unexpected(
        std::string("Updates are disabled in this browser."))));
    return;
  }
  if (busy_) {
    std::move(callback).Run(Reply(base::unexpected(kBusyText)));
    return;
  }
  busy_ = true;
  RunMutation(
      std::move(callback),
      base::BindOnce(&RuntimeLifecycleService::RunUpdateLeased,
                     weak_factory_.GetWeakPtr(), type, std::move(factory),
                     std::move(offer), source, std::move(app_offer)));
}

void RuntimeLifecycleService::RunUpdateLeased(
    UpdateType type,
    Factory factory,
    std::optional<ContainerUpdateOffer> offer,
    ContainerUpdateSource source,
    std::optional<AppUpdateOfferMatch> app_offer,
    ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // The worker owns the lease through replacement, health and rollback.
  // Chromium may discard the UI reply when quitting. Shutdown still waits
  // for this one bounded transaction to settle.
  constexpr base::TaskTraits kUpdateTraits = {
      base::MayBlock(), base::WithBaseSyncPrimitives(),
      base::TaskPriority::USER_VISIBLE,
      base::TaskShutdownBehavior::BLOCK_SHUTDOWN};
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, kUpdateTraits,
          base::BindOnce(&RunImageUpdate, std::move(offer), source,
                         std::move(lease_)),
          base::BindOnce(&RuntimeLifecycleService::OnContainerUpdateDone,
                         weak_factory_.GetWeakPtr(), type, std::move(factory),
                         std::move(app_offer), std::move(callback)))) {
    EndMutation();
  }
}

void RuntimeLifecycleService::OnContainerUpdateDone(
    UpdateType type,
    Factory factory,
    std::optional<AppUpdateOfferMatch> app_offer,
    ReplyCallback callback,
    ContainerResult result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (result.has_value() && type == UpdateType::kAll) {
    EndMutation();
    if (!app_offer) {
      std::move(callback).Run(
          Reply(base::unexpected(std::string(kOfferChanged))));
      return;
    }
    ApplyOfferedAppUpdate(std::move(*app_offer), std::move(factory),
                          std::move(callback));
    return;
  }
  OnCommandDone(std::move(callback), FromContainer(std::move(result)));
}

void RuntimeLifecycleService::GetConnectRouteStatus(Factory factory,
                                                    ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!connect_route_reads_.Join(std::move(callback))) {
    return;
  }
  connect_route_read_ = std::make_unique<ConnectRouteOperation>(
      std::move(factory),
      base::ThreadPool::CreateSequencedTaskRunner(kBlockingTraits),
      std::nullopt, base::BindOnce(&RuntimeLifecycleService::OnConnectRouteRead,
                                  weak_factory_.GetWeakPtr()));
  connect_route_read_->Start();
}

void RuntimeLifecycleService::OnConnectRouteRead(
    base::expected<base::DictValue, std::string> result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  connect_route_read_.reset();
  connect_route_reads_.Finish(FromRuntimeDictionary(std::move(result)));
}

void RuntimeLifecycleService::SetConnectRoute(ConnectRouteSelection selection,
                                              Factory factory,
                                              ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (busy_) {
    std::move(callback).Run(Reply(base::unexpected(kBusyText)));
    return;
  }
  busy_ = true;
  RunMutation(
      std::move(callback),
      base::BindOnce(&RuntimeLifecycleService::SetConnectRouteLeased,
                     weak_factory_.GetWeakPtr(), std::move(selection),
                     std::move(factory)));
}

void RuntimeLifecycleService::SetConnectRouteLeased(
    ConnectRouteSelection selection,
    Factory factory,
    ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  connect_route_write_ = std::make_unique<ConnectRouteOperation>(
      std::move(factory), task_runner_, std::move(selection),
      base::BindOnce(&RuntimeLifecycleService::OnConnectRouteWritten,
                     weak_factory_.GetWeakPtr(), std::move(callback)));
  connect_route_write_->Start();
}

void RuntimeLifecycleService::OnConnectRouteWritten(
    ReplyCallback callback,
    base::expected<base::DictValue, std::string> result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  connect_route_write_.reset();
  OnCommandDone(std::move(callback), FromRuntimeDictionary(std::move(result)));
}

void RuntimeLifecycleService::OnUpdateFacts(Factory factory,
                                            bool has_runtime,
                                            bool refused,
                                            std::string image,
                                            std::vector<std::string> local) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!has_runtime) {
    // The app feed still answers, including when it is not configured.
    // An empty container digest is not "No runtime available".
    OnRemoteDigest(std::move(factory), {}, {}, {});
    return;
  }
  if (refused) {
    // Tauri's check answered none before it read a digest (updater.rs:87-92),
    // so no registry is asked, and no update is offered for a click that the
    // apply would refuse (R1 design, section 4).
    OnRemoteDigest(std::move(factory), std::move(image), {}, {});
    return;
  }
  // remote_oci_digest (apple.rs:669-674): an image reference that does not
  // parse has no remote digest, and a pinned digest is its own.
  base::expected<OciImageRef, std::string> ref = ParseOciImageRef(image);
  if (!ref.has_value() || ref->reference.starts_with("sha256:")) {
    std::string pinned = ref.has_value() ? ref->reference : std::string();
    OnRemoteDigest(std::move(factory), std::move(image), std::move(local),
                   std::move(pinned));
    return;
  }
  DCHECK(!registry_fetch_);
  auto app_factory = factory;
  registry_fetch_ = std::make_unique<RegistryDigestFetch>(
      std::move(factory), std::move(*ref),
      base::BindOnce(&RuntimeLifecycleService::OnRemoteDigest,
                     weak_factory_.GetWeakPtr(), std::move(app_factory),
                     std::move(image), std::move(local)));
  registry_fetch_->Start();
}

void RuntimeLifecycleService::OnRemoteDigest(Factory factory,
                                             std::string image,
                                             std::vector<std::string> local,
                                             std::string remote_digest) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (registry_fetch_) {
    // It is still on the stack.
    base::SequencedTaskRunner::GetCurrentDefault()->DeleteSoon(
        FROM_HERE, std::move(registry_fetch_));
  }
  // An update only when no local digest is the remote one (self r2 m1).
  std::string local_digest = LocalDigestFor(local, remote_digest);
  AppUpdateService::Get().Check(
      std::move(factory),
      base::BindOnce(&RuntimeLifecycleService::OnAppUpdateChecked,
                     weak_factory_.GetWeakPtr(), std::move(image),
                     std::move(local_digest), std::move(remote_digest)));
}

void RuntimeLifecycleService::OnAppUpdateChecked(std::string image,
                                                 std::string local_digest,
                                                 std::string remote_digest,
                                                 AppUpdateCheckState app) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  base::DictValue state =
      UpdateStateValue(local_digest, remote_digest, image, base::Time::Now(),
                       app)
          .Set("container_digest_checked",
               IsSha256Digest(local_digest) && IsSha256Digest(remote_digest));
  if (std::optional<AppUpdateAsset> staged =
          AppUpdateService::Get().StagedOffer()) {
    // The card's Restart click must name the staged release, not a newer
    // feed that arrived after the stage.
    state.Set("restart_pending", true);
    state.Set("has_app_update", true);
    state.Set("app_update_version", staged->version.GetString());
    state.Set("app_update_url", staged->url.spec());
    state.Set("app_update_size", base::NumberToString(staged->size));
    state.Set("app_update_sha256",
              base::ToLowerASCII(base::HexEncode(staged->sha256)));
    state.Set("app_update_error", base::Value());
  } else {
    state.Set("restart_pending", false);
  }
  update_reads_.Finish(Reply(base::Value(std::move(state))));
}

void RuntimeLifecycleService::RunSetup(LifecycleCommand command,
                                       const base::Value* args,
                                       Factory url_loader_factory,
                                       SetupEmitter emit,
                                       ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (command == LifecycleCommand::kGetSetupOptions) {
    if (!setup_option_reads_.Join(std::move(callback))) {
      return;
    }
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, kBlockingTraits, base::BindOnce(&ReadSetupOptions),
            base::BindOnce(&RuntimeLifecycleService::OnSetupOptionsRead,
                           weak_factory_.GetWeakPtr()))) {
      setup_option_reads_.Abandon();
    }
    return;
  }
  const std::optional<SetupSelection> selection =
      command == LifecycleCommand::kApplySetupSelection
          ? ParseApplySetupArgs(args)
          : std::nullopt;
  const std::optional<ApproveSetupArgs> approval =
      command == LifecycleCommand::kApproveSetup ? ParseApproveSetupArgs(args)
                                                 : std::nullopt;
  if (!selection && !approval) {
    std::move(callback).Run(Reply(base::unexpected(kNotAvailable)));
    return;
  }
  if (busy_) {
    std::move(callback).Run(Reply(base::unexpected(kBusyText)));
    return;
  }
  busy_ = true;
  RunMutation(std::move(callback),
              base::BindOnce(&RuntimeLifecycleService::RunSetupLeased,
                             weak_factory_.GetWeakPtr(), selection, approval,
                             std::move(url_loader_factory), std::move(emit)));
}

void RuntimeLifecycleService::RunSetupLeased(
    std::optional<SetupSelection> selection,
    std::optional<ApproveSetupArgs> approval,
    Factory url_loader_factory,
    SetupEmitter emit,
    ReplyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // The sequence's events reach the page on this thread, in order with the
  // reply, which PostTaskAndReplyWithResult posts after them.
  const SetupEmitter posted_emit = base::BindPostTaskToCurrentDefault(emit);
  bool posted = false;
  if (selection) {
    posted = task_runner_->PostTaskAndReplyWithResult(
        FROM_HERE,
        base::BindOnce(&StartApplySetup, *selection, posted_emit,
                       SystemCredentialBroker()),
        base::BindOnce(&RuntimeLifecycleService::OnApplyStarted,
                       weak_factory_.GetWeakPtr(),
                       std::move(url_loader_factory), std::move(emit),
                       std::move(callback)));
  } else {
    posted = task_runner_->PostTaskAndReplyWithResult(
        FROM_HERE,
        base::BindOnce(&StartApproveSetup, *approval, posted_emit,
                       SystemCredentialBroker()),
        base::BindOnce(&RuntimeLifecycleService::OnApproveStarted,
                       weak_factory_.GetWeakPtr(),
                       std::move(url_loader_factory), std::move(emit),
                       std::move(callback)));
  }
  if (!posted) {
    // Only during shutdown.
    EndMutation();
  }
}

void RuntimeLifecycleService::OnSetupOptionsRead(base::Value options) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  setup_option_reads_.Finish(Reply(Result(std::move(options))));
}

void RuntimeLifecycleService::OnApplyStarted(Factory factory,
                                             SetupEmitter emit,
                                             ReplyCallback callback,
                                             ApplyStart start) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (start.pre_existing) {
    pre_existing_ = *start.pre_existing;
  }
  if (start.result) {
    OnCommandDone(std::move(callback), Reply(std::move(*start.result)));
    return;
  }
  // Verify before the selection is saved (setup.rs:318-330).
  const SetupHealthWait::Mode mode = start.placement == SetupPlacement::kRemote
                                         ? SetupHealthWait::Mode::kRemote
                                         : SetupHealthWait::Mode::kLocal;
  WaitForHealth(std::move(factory), start.health_url, kConnectHealthTimeout,
                mode,
                base::BindOnce(&RuntimeLifecycleService::OnConnectHealth,
                               weak_factory_.GetWeakPtr(), std::move(emit),
                               std::move(callback), start.placement,
                               std::move(start.config)));
}

void RuntimeLifecycleService::OnConnectHealth(SetupEmitter emit,
                                              ReplyCallback callback,
                                              SetupPlacement placement,
                                              RuntimeConfig config,
                                              HealthResult health) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ReleaseHealthWait();
  if (!health.has_value()) {
    OnCommandDone(std::move(callback),
                  Reply(base::unexpected(std::move(health.error()))));
    return;
  }
  PostSetupStep(
      base::BindOnce(&FinishConnectSetup, placement, std::move(config), *health,
                     base::BindPostTaskToCurrentDefault(emit)),
      std::move(callback));
}

void RuntimeLifecycleService::OnApproveStarted(Factory factory,
                                               SetupEmitter emit,
                                               ReplyCallback callback,
                                               ApproveStart start) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (start.error) {
    OnCommandDone(std::move(callback),
                  Reply(base::unexpected(std::move(*start.error))));
    return;
  }
  if (start.container) {
    // execute_setup waits for the engine only (setup.rs:1191-1208).
    const GURL container_engine = start.container->engine_health_url;
    WaitForHealth(
        std::move(factory), container_engine, kNativeHealthTimeout,
        SetupHealthWait::Mode::kLocal,
        base::BindOnce(&RuntimeLifecycleService::OnContainerHealth,
                       weak_factory_.GetWeakPtr(), std::move(emit),
                       std::move(callback), std::move(*start.container)));
    return;
  }
  const GURL engine = start.install.engine_health_url;
  WaitForHealth(
      factory, engine, kNativeHealthTimeout, SetupHealthWait::Mode::kLocal,
      base::BindOnce(&RuntimeLifecycleService::OnNativeEngineHealth,
                     weak_factory_.GetWeakPtr(), factory, std::move(emit),
                     std::move(callback), std::move(start.install)));
}

void RuntimeLifecycleService::OnNativeEngineHealth(Factory factory,
                                                   SetupEmitter emit,
                                                   ReplyCallback callback,
                                                   NativeInstall install,
                                                   HealthResult health) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ReleaseHealthWait();
  if (!health.has_value()) {
    EmitSetupFailed(emit, health.error());
    OnCommandDone(std::move(callback),
                  Reply(base::unexpected(std::move(health.error()))));
    return;
  }
  WaitForHealth(
      std::move(factory), GURL(kNativeMagicutorHealthUrl), kNativeHealthTimeout,
      SetupHealthWait::Mode::kLocal,
      base::BindOnce(&RuntimeLifecycleService::OnNativeMagicutorHealth,
                     weak_factory_.GetWeakPtr(), std::move(emit),
                     std::move(callback), std::move(install)));
}

void RuntimeLifecycleService::OnNativeMagicutorHealth(SetupEmitter emit,
                                                      ReplyCallback callback,
                                                      NativeInstall install,
                                                      HealthResult health) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ReleaseHealthWait();
  if (!health.has_value()) {
    EmitSetupFailed(emit, health.error());
    OnCommandDone(std::move(callback),
                  Reply(base::unexpected(std::move(health.error()))));
    return;
  }
  PostSetupStep(base::BindOnce(&FinishNativeSetup, std::move(install),
                               pre_existing_.value_or(PreExistingState()),
                               base::BindPostTaskToCurrentDefault(emit)),
                std::move(callback));
}

void RuntimeLifecycleService::OnContainerHealth(SetupEmitter emit,
                                                ReplyCallback callback,
                                                ContainerInstall install,
                                                HealthResult health) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ReleaseHealthWait();
  if (!health.has_value()) {
    EmitSetupFailed(emit, health.error(),
                    base::StrCat({"Health check timed out: ", health.error()}));
    OnCommandDone(std::move(callback),
                  Reply(base::unexpected(std::move(health.error()))));
    return;
  }
  PostSetupStep(base::BindOnce(&FinishContainerSetup, std::move(install),
                               pre_existing_.value_or(PreExistingState()),
                               base::BindPostTaskToCurrentDefault(emit)),
                std::move(callback));
}

void RuntimeLifecycleService::OnSetupStepDone(ReplyCallback callback,
                                              SetupResult result) {
  OnCommandDone(std::move(callback), Reply(std::move(result)));
}

void RuntimeLifecycleService::WaitForHealth(Factory factory,
                                            const GURL& url,
                                            base::TimeDelta timeout,
                                            SetupHealthWait::Mode mode,
                                            SetupHealthWait::Done done) {
  DCHECK(!health_wait_);
  health_wait_ = std::make_unique<SetupHealthWait>(
      std::move(factory), url, timeout, mode, std::move(done));
  health_wait_->Start();
}

void RuntimeLifecycleService::ReleaseHealthWait() {
  if (health_wait_) {
    base::SequencedTaskRunner::GetCurrentDefault()->DeleteSoon(
        FROM_HERE, std::move(health_wait_));
  }
}

void RuntimeLifecycleService::PostSetupStep(
    base::OnceCallback<SetupResult()> step,
    ReplyCallback callback) {
  if (!task_runner_->PostTaskAndReplyWithResult(
          FROM_HERE, std::move(step),
          base::BindOnce(&RuntimeLifecycleService::OnSetupStepDone,
                         weak_factory_.GetWeakPtr(), std::move(callback)))) {
    // Only during shutdown.
    EndMutation();
  }
}

}  // namespace magican::runtime
