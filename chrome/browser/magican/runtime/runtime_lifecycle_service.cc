// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/runtime_lifecycle_service.h"

#include <sys/stat.h>
#include <unistd.h>

#include <memory>
#include <string_view>

#include "base/barrier_callback.h"
#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/notreached.h"
#include "base/task/thread_pool.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/settings/settings_store.h"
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

// check_local_services' client timeout (health.rs:179-182).
constexpr base::TimeDelta kHealthTimeout = base::Seconds(2);
constexpr size_t kMaxHealthBodyBytes = 64 * 1024;
constexpr size_t kMaxManifestBytes = 1024 * 1024;

constexpr char kBusy[] = "busy";
constexpr char kNotOwner[] = "Managed by Magican Desktop";
constexpr char kContainerUnsupported[] =
    "Container runtimes are not managed by the browser yet";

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
            "The Magican setup page asks for the runtime status."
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

#if defined(ARCH_CPU_ARM64)
// Path::is_file(): follows symlinks, then a regular file.
bool IsRegularFile(const base::FilePath& path) {
  struct stat info = {};
  return stat(path.value().c_str(), &info) == 0 && S_ISREG(info.st_mode);
}
#endif

// installed_by_desktop() (native_runtime.rs:229-233).
bool InstalledByDesktop(const base::FilePath& home) {
  std::string manifest;
  if (!base::ReadFileToStringWithMaxSize(InstallManifestPath(home), &manifest,
                                         kMaxManifestBytes) ||
      !ManifestNamesNativeRuntime(manifest)) {
    return false;
  }
#if defined(ARCH_CPU_ARM64)
  const base::FilePath prefix = InstallPrefix(home);
  if (prefix.empty()) {
    return false;
  }
  for (std::string_view name : kInstalledPrefixFiles) {
    if (!IsRegularFile(prefix.AppendASCII(name))) {
      return false;
    }
  }
  return true;
#else
  // platform_target() refuses Intel Macs (native_runtime.rs:107-113).
  return false;
#endif
}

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

}  // namespace

// static
RuntimeLifecycleService& RuntimeLifecycleService::GetInstance() {
  static base::NoDestructor<RuntimeLifecycleService> instance;
  return *instance;
}

RuntimeLifecycleService::RuntimeLifecycleService()
    : task_runner_(base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
           base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN})) {}

RuntimeLifecycleService::~RuntimeLifecycleService() = default;

void RuntimeLifecycleService::Run(
    LifecycleCommand command,
    scoped_refptr<network::SharedURLLoaderFactory> url_loader_factory,
    ResultCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (command == LifecycleCommand::kGetStatus) {
    task_runner_->PostTaskAndReplyWithResult(
        FROM_HERE, base::BindOnce(&RuntimeLifecycleService::ReadFacts),
        base::BindOnce(&RuntimeLifecycleService::OnFacts,
                       weak_factory_.GetWeakPtr(),
                       std::move(url_loader_factory), std::move(callback)));
    return;
  }
  if (busy_) {
    std::move(callback).Run(base::unexpected(kBusy));
    return;
  }
  busy_ = true;
  if (!task_runner_->PostTaskAndReplyWithResult(
          FROM_HERE,
          base::BindOnce(&RuntimeLifecycleService::RunNativeCommand, command),
          base::BindOnce(&RuntimeLifecycleService::OnCommandDone,
                         weak_factory_.GetWeakPtr(), std::move(callback)))) {
    // Only during shutdown. The callback went with the refused task.
    busy_ = false;
  }
}

// static
RuntimeLifecycleService::Facts RuntimeLifecycleService::ReadFacts() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  Facts facts;
  facts.env_manage = ManageRuntimeFromEnv(
      base::Environment::Create()->GetVar("MAGICIAN_DESKTOP_MANAGE_RUNTIME"));
  const base::FilePath home = HomeDirectory();
  if (home.empty()) {
    return facts;
  }
  // A missing file is an empty document, which is every default.
  const auto toml =
      settings::ReadConfigFile(settings::ConfigPathForHome(home, "macos"));
  if (toml.has_value()) {
    facts.config = ParseRuntimeConfig(*toml);
  }
  facts.installed_by_desktop = InstalledByDesktop(home);
  return facts;
}

// static
LaunchAgentResult RuntimeLifecycleService::RunNativeCommand(
    LifecycleCommand command) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::FilePath home = HomeDirectory();
  if (!BrowserOwnsRuntimeLifecycle(SupportDirectory(home))) {
    return base::unexpected(kNotOwner);
  }
  const Facts facts = ReadFacts();
  if (ChoosePlacement(facts.installed_by_desktop, facts.config,
                      facts.env_manage) != Placement::kNative) {
    return base::unexpected(kContainerUnsupported);
  }
  SystemLaunchctlRunner runner;
  const uid_t uid = geteuid();
  switch (command) {
    case LifecycleCommand::kStartContainer:
      return EnsureServiceStarted(runner, uid, LaunchAgentPlistPath(home));
    case LifecycleCommand::kStopContainer:
      return StopService(runner, uid);
    case LifecycleCommand::kRestartContainer:
      return RestartService(runner, uid);
    case LifecycleCommand::kGetStatus:
      break;
  }
  NOTREACHED();
}

void RuntimeLifecycleService::OnFacts(
    scoped_refptr<network::SharedURLLoaderFactory> factory,
    ResultCallback callback,
    Facts facts) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Placement placement = ChoosePlacement(facts.installed_by_desktop,
                                              facts.config, facts.env_manage);
  if (placement == Placement::kContainer) {
    std::move(callback).Run(base::unexpected(kContainerUnsupported));
    return;
  }
  const GURL magician = MagicianHealthUrl(facts.config);
  const GURL magicutor = MagicutorHealthUrl(facts.config);
  // Both checks run at once, as check_local_services joins them.
  const auto barrier = base::BarrierCallback<std::pair<int, bool>>(
      2, base::BindOnce(&RuntimeLifecycleService::OnHealth,
                        weak_factory_.GetWeakPtr(), placement,
                        std::move(facts.config), std::move(callback)));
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

void RuntimeLifecycleService::OnHealth(
    Placement placement,
    RuntimeConfig config,
    ResultCallback callback,
    std::vector<std::pair<int, bool>> results) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  bool magician_healthy = false;
  bool magicutor_healthy = false;
  for (const auto& [index, healthy] : results) {
    if (index == 0) {
      magician_healthy = healthy;
    } else {
      magicutor_healthy = healthy;
    }
  }
  std::move(callback).Run(base::Value(
      StatusFor(placement, config, magician_healthy, magicutor_healthy)));
}

void RuntimeLifecycleService::OnCommandDone(ResultCallback callback,
                                            LaunchAgentResult result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  busy_ = false;
  if (!result.has_value()) {
    std::move(callback).Run(base::unexpected(std::move(result.error())));
    return;
  }
  // Tauri's Ok(()) reaches the page as null.
  std::move(callback).Run(base::Value());
}

}  // namespace magican::runtime
