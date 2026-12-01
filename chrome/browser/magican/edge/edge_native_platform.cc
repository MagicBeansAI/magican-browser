// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_native_platform.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>

#include "base/callback_list.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/credential/credential_engine_snapshot.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/edge/edge_browser.h"
#include "chrome/browser/magican/edge/edge_host.h"
#include "chrome/browser/magican/edge/edge_protocol.h"
#include "chrome/browser/magican/host/forward_table.h"
#include "chrome/browser/magican/host/host_group4.h"
#include "chrome/browser/magican/host/host_route_process.h"
#include "chrome/browser/magican/host/token_files.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/profiles/profile.h"
#include "url/gurl.h"

namespace magican::edge {
namespace {

constexpr auto kRefreshInterval = base::Seconds(3);
constexpr auto kReadinessInterval = base::Seconds(15);
constexpr auto kCuaProbeTimeout = base::Seconds(2);
constexpr size_t kMaxCuaOperations = 64;

struct HostReadiness {
  std::vector<std::string> cua_operations;
  bool messages_available = false;
};

struct SelectedEngine {
  base::FilePath runtime_root;
  GURL origin;
  credential::EngineSessionTag tag;

  bool operator==(const SelectedEngine&) const = default;
};

struct ProbeResult {
  EdgeConfiguration config;
  credential::EngineSessionTag tag;
  std::optional<HostReadiness> readiness;
};

std::vector<std::string> ProbeCuaInventory() {
  const auto binary = host::ResolveHostCuaDriver();
  if (!binary) {
    return {};
  }
  base::CommandLine status(*binary);
  status.AppendArg("status");
  const auto live = host::RunHostCommand(status, kCuaProbeTimeout, -1);
  if (!live || live->exit_code != 0) {
    return {};
  }
  base::CommandLine list(*binary);
  list.AppendArg("list-tools");
  const auto inventory = host::RunHostCommand(list, kCuaProbeTimeout, -1);
  return inventory && inventory->exit_code == 0
             ? ParseEdgeCuaInventory(inventory->stdout_text)
             : std::vector<std::string>();
}

HostReadiness ProbeHostReadiness(const base::FilePath& root) {
  // This process can assert its own FDA status when it serves the native
  // query. An unknown status on the coexistence path omits the capability.
  const bool native_messages =
      host::BrowserOwnsHostGateway(root) &&
      host::IsCheckedHostRoute("POST", "/host/imessage/query");
  return {
      .cua_operations = ProbeCuaInventory(),
      .messages_available =
          native_messages &&
          credential::CreateMacTccStatus()->Read().full_disk_access ==
              "granted",
  };
}

std::optional<SelectedEngine> ReadSelectedEngine() {
  const auto root = host::ResolveGatewayRuntimeRoot();
  if (!root.IsAbsolute() || !BrowserEdgeSelected(root)) {
    return std::nullopt;
  }
  const auto document = settings::ReadConfigFile(
      settings::ConfigPathForHome(base::GetHomeDir(), "macos"));
  if (!document) {
    return std::nullopt;
  }
  const auto configured = settings::ReadEngineBaseUrl(*document);
  const GURL origin(base::TrimWhitespaceASCII(configured, base::TRIM_ALL));
  if (!IsRemoteEdgeOrigin(origin)) {
    return std::nullopt;
  }
  const auto tag = credential::ReadEngineSessionTag(origin);
  if (!tag) {
    return std::nullopt;
  }
  return SelectedEngine{root, origin, *tag};
}

std::optional<ProbeResult> ReadSnapshot(base::FilePath previous_root,
                                        bool check_host) {
  const auto selected = ReadSelectedEngine();
  if (!selected) {
    return std::nullopt;
  }
  std::optional<HostReadiness> readiness;
  if (check_host || selected->runtime_root != previous_root) {
    readiness = ProbeHostReadiness(selected->runtime_root);
    // The bounded subprocess probes can take seconds. Re-read the selected
    // engine so a sign-out or origin change during them cannot be published.
    if (ReadSelectedEngine() != selected) {
      return std::nullopt;
    }
  }
  return ProbeResult{
      .config = {.runtime_root = selected->runtime_root,
                 .origin = selected->origin,
                 .credential_revision = 0,
                 .engine_session_active = true,
                 .cua_operations = {},
                 .messages_available = false},
      .tag = selected->tag,
      .readiness = std::move(readiness),
  };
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
    refresh_pending_ = base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(
            &ReadSnapshot,
            configuration_ ? configuration_->runtime_root : base::FilePath(),
            last_readiness_.is_null() ||
                base::TimeTicks::Now() - last_readiness_ >= kReadinessInterval),
        base::BindOnce(&NativeEdgePlatform::OnSnapshot,
                       weak_factory_.GetWeakPtr()));
  }

  void OnSnapshot(std::optional<ProbeResult> snapshot) {
    refresh_pending_ = false;
    if (!snapshot) {
      if (configuration_) {
        ++credential_revision_;
        configuration_.reset();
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
      engine_tag_ = snapshot->tag;
    }
    auto& next = snapshot->config;
    next.credential_revision = credential_revision_;
    if (snapshot->readiness) {
      last_readiness_ = base::TimeTicks::Now();
      next.cua_operations = std::move(snapshot->readiness->cua_operations);
      next.messages_available = snapshot->readiness->messages_available;
    } else if (same_identity) {
      next.cua_operations = configuration_->cua_operations;
      next.messages_available = configuration_->messages_available;
    }
    if (configuration_ != next) {
      configuration_ = std::move(next);
      changed_.Notify();
    }
  }

  const std::unique_ptr<credential::EdgeCredentialProvider> credentials_;
  base::FilePath profile_path_;
  base::RepeatingClosureList changed_;
  base::RepeatingTimer timer_;
  uint64_t credential_revision_ = 0;
  std::optional<credential::EngineSessionTag> engine_tag_;
  std::optional<EdgeConfiguration> configuration_;
  base::TimeTicks last_readiness_;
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
