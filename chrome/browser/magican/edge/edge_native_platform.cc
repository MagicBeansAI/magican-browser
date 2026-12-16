// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_native_platform.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/magican/credential/credential_engine_snapshot.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/credential/credential_mac.h"
#endif
#include "chrome/browser/magican/edge/edge_browser.h"
#include "chrome/browser/magican/edge/edge_host.h"
#include "chrome/browser/magican/edge/edge_protocol.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/host/host_group4.h"
#include "chrome/browser/magican/host/host_route_process.h"
#include "chrome/browser/magican/host/token_files.h"
#include "chrome/browser/magican/os/accessibility_control.h"
#include "chrome/browser/magican/os/command.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "chrome/browser/magican/settings/settings_service.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/profiles/profile.h"
#include "content/public/browser/storage_partition.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/os/browser_accessibility_control_mac.h"
#endif

namespace magican::edge {
namespace {

constexpr auto kRefreshInterval = base::Seconds(3);
constexpr auto kReadinessInterval = base::Seconds(15);
constexpr auto kCuaProbeTimeout = base::Seconds(2);
constexpr size_t kMaxCuaOperations = 64;

struct HostReadiness {
  std::vector<std::string> cua_operations;
  HostReadinessTokens tokens;
};

struct SelectedEngine {
  base::FilePath runtime_root;
  GURL origin;
  credential::EngineSessionTag tag;
  uint64_t route_revision;
  std::optional<uint64_t> session_generation;

  bool operator==(const SelectedEngine&) const = default;
};

struct EngineSnapshot {
  EdgeConfiguration config;
  credential::EngineSessionTag tag;
  std::optional<HostReadiness> readiness;
};

// The CuaDriver probe, `<driver> status` or `<driver> list-tools`. On macOS it
// comes from the browser's accessibility control. On Linux the accessibility
// control is P7-linux L6's and this target does not depend on it: the two
// arguments are the same there, so the command is built here (P7-linux L12).
os::OsResult<os::Command> CuaProbeCommand(const base::FilePath& binary,
                                          os::DriverProbe probe) {
#if BUILDFLAG(IS_MAC)
  return os::BrowserAccessibilityControl().DriverProbeCommand(binary, probe,
                                                              kCuaProbeTimeout);
#else
  base::CommandLine command(binary);
  command.AppendArg(probe == os::DriverProbe::kStatus ? "status"
                                                      : "list-tools");
  return os::Command{std::move(command), kCuaProbeTimeout};
#endif
}

std::vector<std::string> ProbeCuaInventory() {
  const auto binary = host::ResolveHostCuaDriver();
  if (!binary) {
    return {};
  }
  const auto status = CuaProbeCommand(*binary, os::DriverProbe::kStatus);
  if (!status) {
    return {};
  }
  const auto live = host::RunHostCommand(status->argv, status->timeout, -1);
  if (!live || live->exit_code != 0) {
    return {};
  }
  const auto list = CuaProbeCommand(*binary, os::DriverProbe::kListTools);
  if (!list) {
    return {};
  }
  const auto inventory = host::RunHostCommand(list->argv, list->timeout, -1);
  return inventory && inventory->exit_code == 0
             ? ParseEdgeCuaInventory(inventory->stdout_text)
             : std::vector<std::string>();
}

HostReadiness ProbeHostReadiness(const base::FilePath& root) {
  const auto tokens = CheckHostReadinessTokens(root);
  return {.cua_operations =
              tokens.host ? ProbeCuaInventory() : std::vector<std::string>(),
          .tokens = tokens};
}

std::optional<SelectedEngine> ReadSelectedEngine(const base::FilePath& root) {
  if (!BrowserEdgeSelected(root)) {
    return std::nullopt;
  }
  const auto route = ReadSelectedSettingsEngineRoute();
  if (!route || !IsRemoteEdgeOrigin(route->url)) {
    return std::nullopt;
  }
#if BUILDFLAG(IS_MAC)
  const auto session = credential::EngineSessionGeneration();
  if (!session)
    return std::nullopt;
#endif
  const auto tag = credential::ReadEngineSessionTag(route->url);
  if (!tag) {
    return std::nullopt;
  }
  if (route->revision != settings::EngineRouteRevision())
    return std::nullopt;
#if BUILDFLAG(IS_MAC)
  if (session != credential::EngineSessionGeneration())
    return std::nullopt;
  return SelectedEngine{root, route->url, *tag, route->revision, session};
#else
  return SelectedEngine{root, route->url, *tag, route->revision, std::nullopt};
#endif
}

std::optional<EngineSnapshot> ReadSnapshot(const base::FilePath& root,
                                           base::FilePath previous_root,
                                           bool check_host) {
  const auto selected = ReadSelectedEngine(root);
  if (!selected) {
    return std::nullopt;
  }
  std::optional<HostReadiness> readiness;
  if (check_host || selected->runtime_root != previous_root) {
    readiness = ProbeHostReadiness(selected->runtime_root);
    // The bounded subprocess probes can take seconds. Re-read the selected
    // engine so a sign-out or origin change during them cannot be published.
    if (ReadSelectedEngine(root) != selected ||
        host::ResolveGatewayRuntimeRoot() != root) {
      return std::nullopt;
    }
  }
  return EngineSnapshot{
      .config = {.runtime_root = selected->runtime_root,
                 .origin = selected->origin,
                 .credential_revision = 0,
                 .settings_route_revision = selected->route_revision,
                 .engine_session_generation = selected->session_generation,
                 .engine_session_active = true,
                 .cua_operations = {},
                 .messages_available = false},
      .tag = selected->tag,
      .readiness = std::move(readiness),
  };
}

struct ProbeResult {
  bool browser_selected;
  std::optional<EngineSnapshot> engine;
};

ProbeResult ReadProviderState(base::FilePath previous_root, bool check_host) {
  const auto root = host::ResolveGatewayRuntimeRoot();
  auto engine = ReadSnapshot(root, std::move(previous_root), check_host);
  const bool browser_selected = BrowserEdgeSelected(root);
  return {browser_selected,
          browser_selected ? std::move(engine) : std::nullopt};
}

class NativeEdgePlatform final : public EdgeBrowserPlatform {
 public:
  NativeEdgePlatform()
      : credentials_(credential::CreateEdgeCredentialProvider()) {}
  ~NativeEdgePlatform() override = default;

  std::optional<EdgeConfiguration> GetEdgeConfiguration(
      Profile& profile) override {
    return profile.GetPath() == profile_path_ && !profile.IsOffTheRecord()
               ? configuration_
               : std::nullopt;
  }

  bool BrowserSelected() const override { return browser_selected_; }

  base::CallbackListSubscription WatchEdgeConfiguration(
      Profile& profile,
      base::RepeatingClosure changed) override {
    if (!profile.IsRegularProfile() || profile.IsOffTheRecord() ||
        (!profile_path_.empty() && profile.GetPath() != profile_path_)) {
      return {};
    }
    auto subscription = changed_.Add(std::move(changed));
    if (profile_path_.empty()) {
      profile_path_ = profile.GetPath();
      host_factory_ = profile.GetDefaultStoragePartition()
                          ->GetURLLoaderFactoryForBrowserProcess();
      timer_.Start(FROM_HERE, kRefreshInterval, this,
                   &NativeEdgePlatform::Refresh);
      Refresh();
    }
    return subscription;
  }

  void ReadAuthorizedEdgeProfile(GURL origin, Callback reply) override {
    if (Allows(origin)) {
      credentials_->ReadAuthorizedEdgeProfile(origin,
                                              CurrentReply(std::move(reply)));
    } else {
      std::move(reply).Run(std::nullopt);
    }
  }

  void ReadAuthorizedEdgeWorkspaceProfile(GURL origin, std::string principal,
                                           std::string workspace,
                                           Callback reply) override {
    if (Allows(origin)) {
      credentials_->ReadAuthorizedEdgeWorkspaceProfile(
          origin, std::move(principal), std::move(workspace),
          CurrentReply(std::move(reply)));
    } else {
      std::move(reply).Run(std::nullopt);
    }
  }

  void RetryEdgeProfileAuthorization(GURL origin, Callback reply) override {
    if (Allows(origin)) {
      credentials_->RetryEdgeProfileAuthorization(
          origin, CurrentReply(std::move(reply)));
    } else {
      std::move(reply).Run(std::nullopt);
    }
  }

  void StoreEdgeProfile(GURL origin,
                        std::string profile_json,
                        MutationCallback reply) override {
    if (Allows(origin)) {
      credentials_->StoreEdgeProfile(origin, std::move(profile_json),
                                     CurrentReply(std::move(reply)));
    } else {
      std::move(reply).Run(false);
    }
  }

  void StoreEdgeWorkspaceProfile(GURL origin, std::string profile_json,
                                 MutationCallback reply) override {
    if (Allows(origin)) {
      credentials_->StoreEdgeWorkspaceProfile(origin, std::move(profile_json),
                                              CurrentReply(std::move(reply)));
    } else {
      std::move(reply).Run(false);
    }
  }

  void ReadAuthorizedEngineBearer(GURL origin, Callback reply) override {
    if (Allows(origin)) {
      credentials_->ReadAuthorizedEngineBearer(origin,
                                               CurrentReply(std::move(reply)));
    } else {
      std::move(reply).Run(std::nullopt);
    }
  }

  void DeleteEdgeProfile(GURL origin,
                         std::string device_id,
                         MutationCallback reply) override {
    if (Allows(origin)) {
      credentials_->DeleteEdgeProfile(origin, std::move(device_id),
                                      CurrentReply(std::move(reply)));
    } else {
      std::move(reply).Run(false);
    }
  }

 private:
  bool Allows(const GURL& origin) const {
    return configuration_ && configuration_->origin == origin;
  }

  template <typename T>
  base::OnceCallback<void(T)> CurrentReply(base::OnceCallback<void(T)> reply) {
    return base::BindOnce(
        [](base::WeakPtr<NativeEdgePlatform> self, uint64_t revision,
           base::OnceCallback<void(T)> reply, T value) {
          const bool current = self && self->configuration_ &&
                               self->credential_revision_ == revision;
          std::move(reply).Run(current ? std::move(value) : T{});
        },
        weak_factory_.GetWeakPtr(), credential_revision_, std::move(reply));
  }

  void Refresh() {
    if (refresh_pending_) {
      return;
    }
    // The Linux engine session read waits on the Secret Service bus.
    refresh_pending_ = base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(
            &ReadProviderState,
            configuration_ ? configuration_->runtime_root : base::FilePath(),
            last_readiness_.is_null() ||
                base::TimeTicks::Now() - last_readiness_ >= kReadinessInterval),
        base::BindOnce(&NativeEdgePlatform::OnSnapshot,
                       weak_factory_.GetWeakPtr()));
  }

  void OnSnapshot(ProbeResult result) {
    refresh_pending_ = false;
    browser_selected_ = result.browser_selected;
    auto& snapshot = result.engine;
    if (snapshot && snapshot->config.settings_route_revision !=
                        settings::EngineRouteRevision())
      snapshot.reset();
#if BUILDFLAG(IS_MAC)
    if (snapshot && (!credential::EngineSessionGeneration() ||
                     snapshot->config.engine_session_generation !=
                         credential::EngineSessionGeneration()))
      snapshot.reset();
#endif
    if (!snapshot) {
      if (configuration_) {
        ++credential_revision_;
        configuration_.reset();
        host_probe_.reset();
        engine_tag_.reset();
        last_readiness_ = {};
        changed_.Notify();
      }
      return;
    }
    const bool same_identity =
        configuration_ && configuration_->origin == snapshot->config.origin &&
        configuration_->runtime_root == snapshot->config.runtime_root &&
        engine_tag_ == snapshot->tag;
    if (!same_identity) {
      ++credential_revision_;
      host_probe_.reset();
      engine_tag_ = snapshot->tag;
      last_readiness_ = {};
    }
    auto& next = snapshot->config;
    next.credential_revision = credential_revision_;
    if (same_identity) {
      next.cua_operations = configuration_->cua_operations;
      next.messages_available = configuration_->messages_available;
    }
    if (snapshot->readiness) {
      last_readiness_ = base::TimeTicks::Now();
      if (!snapshot->readiness->tokens.host) {
        host_probe_.reset();
        next.cua_operations.clear();
        next.messages_available = false;
      }
    }
    if (configuration_ != next) {
      configuration_ = std::move(next);
      changed_.Notify();
    }
    if (snapshot->readiness && snapshot->readiness->tokens.host) {
      // Require a live authenticated gateway before advertising CUA. Only a
      // positive status from the acting Messages owner admits its capability.
      host_probe_ = std::make_unique<HostRequest>(
          host_factory_,
          base::BindOnce(&NativeEdgePlatform::OnHostReadiness,
                         weak_factory_.GetWeakPtr(), credential_revision_,
                         std::move(*snapshot->readiness)));
      host_probe_->StartReadiness(configuration_->runtime_root);
    }
  }

  void OnHostReadiness(uint64_t revision,
                       HostReadiness readiness,
                       std::optional<base::Value> response,
                       std::string /*error*/) {
    if (revision != credential_revision_ || !configuration_) {
      return;
    }
    host_probe_.reset();
    const auto* status = response ? response->GetIfDict() : nullptr;
    const auto* readable = status ? status->Find("readable") : nullptr;
    if (!readable || (!readable->is_bool() && !readable->is_none())) {
      readiness.cua_operations.clear();
    }
    const bool messages = readiness.tokens.messages && readable &&
                          readable->is_bool() && readable->GetBool();
    if (configuration_->cua_operations != readiness.cua_operations ||
        configuration_->messages_available != messages) {
      configuration_->cua_operations = std::move(readiness.cua_operations);
      configuration_->messages_available = messages;
      changed_.Notify();
    }
  }

  const std::unique_ptr<credential::EdgeCredentialProvider> credentials_;
  base::FilePath profile_path_;
  scoped_refptr<network::SharedURLLoaderFactory> host_factory_;
  std::unique_ptr<HostRequest> host_probe_;
  base::RepeatingClosureList changed_;
  base::RepeatingTimer timer_;
  uint64_t credential_revision_ = 0;
  std::optional<credential::EngineSessionTag> engine_tag_;
  std::optional<EdgeConfiguration> configuration_;
  base::TimeTicks last_readiness_;
  bool browser_selected_ = false;
  bool refresh_pending_ = false;
  base::WeakPtrFactory<NativeEdgePlatform> weak_factory_{this};
};

}  // namespace

std::vector<std::string> ParseEdgeCuaInventory(std::string_view output) {
  std::vector<std::string> names;
  for (auto line : base::SplitStringPiece(output, "\n", base::TRIM_WHITESPACE,
                                          base::SPLIT_WANT_NONEMPTY)) {
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) {
      continue;
    }
    const auto name =
        base::TrimWhitespaceASCII(line.substr(0, colon), base::TRIM_ALL);
    if (!IsOperationToken(name) || !host::IsLegacyAxActionName(name) ||
        name == "serve" || name == "status" || name == "doctor" ||
        name == "stop" || std::ranges::find(names, name) != names.end()) {
      continue;
    }
    names.emplace_back(name);
    if (names.size() == kMaxCuaOperations) {
      break;
    }
  }
  std::ranges::sort(names);
  return names;
}

std::unique_ptr<EdgeBrowserPlatform> CreateNativeEdgeBrowserPlatform() {
  return std::make_unique<NativeEdgePlatform>();
}

}  // namespace magican::edge
