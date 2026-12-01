// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/setup_runner.h"

#include <unistd.h>

#include <memory>
#include <string_view>
#include <utility>
#include <vector>

#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/synchronization/lock.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "chrome/browser/magican/runtime/container_runtime.h"
#include "chrome/browser/magican/runtime/host_prerequisites.h"
#include "chrome/browser/magican/runtime/launch_agent_mac.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "chrome/browser/magican/runtime/native_package.h"
#include "chrome/browser/magican/runtime/native_service.h"
#include "chrome/browser/magican/runtime/runtime_facts.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/tool_runner.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "chrome/browser/magican/settings/settings_store.h"

namespace magican::runtime {
namespace {

constexpr char kNoNativePackage[] =
    "No compatible native Magician backend package is available";
// docker info's limit in is_available (container/docker.rs:67-78). Apple's
// checks have none in Tauri.
constexpr base::TimeDelta kDockerInfoTimeout = base::Seconds(5);
constexpr base::TimeDelta kProbeTimeout = base::Seconds(10);

struct Context {
  RuntimeFacts facts;
  base::FilePath support;
  base::FilePath prefix;
};

Context ReadContext() {
  Context context;
  context.facts = ReadRuntimeFacts();
  context.support = SupportDirectory(context.facts.home);
  context.prefix = InstallPrefix(context.facts.home);
  return context;
}

base::FilePath RootDirFor(const Context& context, const RuntimeConfig& config) {
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  return RuntimeRootDir(
      [&env](std::string_view key) {
        // GetVar takes a cstring_view, which needs a NUL-terminated string.
        return env->GetVar(std::string(key));
      },
      config, context.facts.home, context.support);
}

void Progress(const SetupEmitter& emit,
              SetupStep step,
              double progress,
              std::string_view message) {
  emit.Run(kSetupProgressEvent,
           base::Value(SetupProgressValue(step, progress, message)));
}

bool VersionOk(const base::FilePath& program) {
  return RunTool(program, {"--version"}, kProbeTimeout).success();
}

// ContainerRuntime::is_available (container/docker.rs:67-78,
// container/apple.rs:165-167).
bool ContainerRuntimeAvailable(ContainerCli& cli) {
  if (cli.tool() == ContainerTool::kDocker) {
    return cli.Run({"info"}, kDockerInfoTimeout).success();
  }
  return cli.Run({"--version"}, kProbeTimeout).success() &&
         cli.Run({"system", "status"}, kProbeTimeout).success();
}

// save_selected_config (setup.rs:482-491) through G2's band-1 writer, under
// the lock the settings socket holds. launch_at_login is Tauri's until P2-12
// (C1 Q3).
base::expected<void, std::string> SaveSelectedConfig(
    const Context& context,
    const RuntimeConfig& next) {
  // Checked again here: the owner may have changed during the health waits
  // since the command was admitted (self r1 m5).
  if (!BrowserOwnsRuntimeLifecycle(context.support)) {
    return base::unexpected(kNotOwnerText);
  }
  const base::FilePath path =
      settings::ConfigPathForHome(context.facts.home, "macos");
  if (path.empty()) {
    return base::unexpected("Could not locate magician.toml");
  }
  {
    base::AutoLock lock(settings::ConfigFileLock());
    base::expected<settings::DocumentResult, settings::DocumentError> saved =
        settings::ReadConfigFile(path)
            .and_then(&settings::SettingsForCaller)
            .and_then([&next](const std::string& caller) {
              return settings::EditSettingsFields(caller,
                                                  SetupConfigEdits(next));
            })
            .and_then([&path](const std::string& edited) {
              return settings::SetDocument(path, edited,
                                           settings::InstalledSpeechHelper());
            });
    if (!saved.has_value()) {
      return base::unexpected(
          base::StrCat({"Could not save magician.toml: ",
                        settings::DocumentErrorText(saved.error())}));
    }
  }
  return MarkOnboardingIncomplete(context.support, EngineBaseUrl(next));
}

// Tauri's container consent plan, ported for when container creation lands
// (slice 4). Unused until then: apply refuses the managed container before
// it (slice 3 r2 n1).
[[maybe_unused]] void ContainerConsent(const Context& context,
                                       const RuntimeConfig& next,
                                       const SetupEmitter& emit,
                                       ApplyStart& start) {
  const ContainerTool tool = DetectContainerTool();
  SystemContainerCli cli(tool, ResolveToolProgram(tool));
  bool replace = false;
  if (ContainerRuntimeAvailable(cli)) {
    const base::expected<ContainerStatus, std::string> status =
        InspectContainer(cli, next.container_name);
    if (!status.has_value()) {
      start.result = base::unexpected(base::StrCat(
          {"Failed to inspect the backend container: ", status.error()}));
      return;
    }
    replace =
        *status != ContainerStatus::kNotFound &&
        ManagedContainerConfigurationChanged(
            context.facts.config, context.facts.installed_by_desktop, next);
  }
  // check_and_request_consent (setup.rs:711-815).
  Progress(emit, SetupStep::kCheckingPrerequisites, 0.0,
           "Checking system requirements...");
  SystemHostTools host;
  start.pre_existing =
      SnapshotPreExisting(host, context.prefix,
                          LaunchAgentPlistPath(context.facts.home), &VersionOk);
  InstallPlan plan;
  plan.needs_runtime_install = !ContainerRuntimeAvailable(cli);
  plan.host_prerequisites =
      HostPrerequisitePlan(host, SetupPlacement::kManagedContainer);
  for (const HostPrerequisitePlanItem& item : plan.host_prerequisites) {
    plan.needs_homebrew |= item.id == "homebrew" && !item.installed;
  }
  const bool needs_image_pull =
      !cli.Run({"image", "inspect", next.container_image}, kInspectTimeout)
           .success();
  plan.runtime_name = std::string(ContainerToolName(tool));
  plan.replaces_existing_container = replace;
  plan.summary = ContainerConsentSummary(
      plan.host_prerequisites, plan.runtime_name, plan.needs_runtime_install,
      needs_image_pull, replace);
  Progress(emit, SetupStep::kAwaitingConsent, 0.05, "Waiting for approval...");
  emit.Run(kSetupConsentEvent, base::Value(InstallPlanValue(plan)));
  start.result = base::Value(
      SetupStartValue("install", &plan, replace, kContainerReviewMessage));
}

void NativeConsent(const Context& context,
                   const RuntimeConfig& next,
                   const SetupEmitter& emit,
                   ApplyStart& start) {
  const NativeAvailability availability = NativeAvailabilityNow(context.prefix);
  if (!availability.source) {
    start.result =
        base::unexpected(availability.reason.value_or(kNoNativePackage));
    return;
  }
  base::expected<std::pair<std::string, bool>, std::string> summary =
      PackageSummary(*availability.source, context.prefix);
  if (!summary.has_value()) {
    start.result = base::unexpected(std::move(summary.error()));
    return;
  }
  SystemHostTools host;
  start.pre_existing =
      SnapshotPreExisting(host, context.prefix,
                          LaunchAgentPlistPath(context.facts.home), &VersionOk);
  InstallPlan plan;
  plan.runtime_name = kNativeRuntimeName;
  plan.needs_runtime_install = true;
  plan.host_prerequisites =
      HostPrerequisitePlan(host, SetupPlacement::kNativeInstall);
  for (const HostPrerequisitePlanItem& item : plan.host_prerequisites) {
    plan.needs_homebrew |= item.id == "homebrew" && !item.installed;
  }
  plan.summary = NativeConsentSummary(
      summary->first, availability.source->path.value(),
      availability.source->kind == PackageSourceKind::kCheckout,
      plan.host_prerequisites, summary->second,
      NativeRuntimeRoot(next, RootDirFor(context, next)));
  emit.Run(kSetupConsentEvent, base::Value(InstallPlanValue(plan)));
  start.result = base::Value(
      SetupStartValue("install", &plan, false, kNativeReviewMessage));
}

class SystemNativeServiceTools : public NativeServiceTools {
 public:
  SystemNativeServiceTools();
  ~SystemNativeServiceTools() override;

  ToolResult RunScript(const base::FilePath& python,
                       const std::vector<std::string>& args) override {
    ToolOptions options;
    options.new_process_group = true;
    return RunToolWith(python, args, kServiceScriptTimeout, options);
  }
  LaunchctlRunner& launchctl() override { return launchctl_; }
  HostTools& host() override { return host_; }

 private:
  SystemLaunchctlRunner launchctl_;
  SystemHostTools host_;
};

SystemNativeServiceTools::SystemNativeServiceTools() = default;
SystemNativeServiceTools::~SystemNativeServiceTools() = default;

// Failed, then the same error, as `inspect_err(emit Failed)` does.
std::string Fail(const SetupEmitter& emit, std::string error) {
  EmitSetupFailed(emit, error);
  return error;
}

}  // namespace

void EmitSetupFailed(const SetupEmitter& emit, const std::string& error) {
  emit.Run(kSetupProgressEvent, base::Value(SetupFailedValue(error)));
}

base::Value ReadSetupOptions() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const Context context = ReadContext();
  const NativeAvailability availability = NativeAvailabilityNow(context.prefix);
  return base::Value(SetupOptionsValue(
      context.facts.config, context.facts.installed_by_desktop,
      RootDirFor(context, context.facts.config),
      NativeOption{availability.source.has_value(), availability.reason}));
}

ApplyStart StartApplySetup(const SetupSelection& selection,
                           const SetupEmitter& emit) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  ApplyStart start;
  const Context context = ReadContext();
  if (!BrowserOwnsRuntimeLifecycle(context.support)) {
    start.result = base::unexpected(kNotOwnerText);
    return start;
  }
  base::expected<RuntimeConfig, std::string> configured =
      ConfiguredForSelection(context.facts.config, selection);
  if (!configured.has_value()) {
    start.result = base::unexpected(std::move(configured.error()));
    return start;
  }
  start.placement = selection.placement;
  start.config = std::move(*configured);
  switch (selection.placement) {
    case SetupPlacement::kExistingLocal:
    case SetupPlacement::kRemote:
      // engine_url("/health"), which is also the remote origin's /health.
      start.health_url = MagicianHealthUrl(start.config);
      break;
    case SetupPlacement::kManagedContainer:
      // Refused before the container probes and consent screen: the page
      // can preselect this unavailable option on a fresh config (r2 n1).
      start.result = base::unexpected(kContainerSetupUnavailable);
      return start;
    case SetupPlacement::kNativeInstall:
      NativeConsent(context, start.config, emit, start);
      break;
  }
  return start;
}

SetupResult FinishConnectSetup(SetupPlacement placement,
                               const RuntimeConfig& config,
                               bool access_enrollment_required,
                               const SetupEmitter& emit) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const Context context = ReadContext();
  if (auto saved = SaveSelectedConfig(context, config); !saved.has_value()) {
    return base::unexpected(std::move(saved.error()));
  }
  std::string_view next_action = "authenticate";
  std::string_view message = kLocalConnectedMessage;
  if (placement == SetupPlacement::kRemote) {
    if (access_enrollment_required) {
      next_action = "edge_enrollment";
      message = kRemoteEnrollMessage;
    } else {
      message = kRemoteVerifiedMessage;
    }
  }
  Progress(emit, SetupStep::kReady, 1.0, message);
  return base::Value(SetupStartValue(next_action, nullptr, false, message));
}

ApproveStart StartApproveSetup(const ApproveSetupArgs& args,
                               const SetupEmitter& emit) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  ApproveStart start;
  const Context context = ReadContext();
  if (!BrowserOwnsRuntimeLifecycle(context.support)) {
    start.error = kNotOwnerText;
    return start;
  }
  base::expected<RuntimeConfig, std::string> configured =
      ConfiguredForSelection(context.facts.config, args.selection);
  if (!configured.has_value()) {
    start.error = std::move(configured.error());
    return start;
  }
  const RuntimeConfig& next = *configured;
  switch (args.selection.placement) {
    case SetupPlacement::kExistingLocal:
    case SetupPlacement::kRemote:
      start.error = "Setup approval requires an installable local backend";
      return start;
    case SetupPlacement::kManagedContainer:
      // Refused before the selection is saved: nothing changes.
      start.error = kContainerSetupUnavailable;
      return start;
    case SetupPlacement::kNativeInstall:
      break;
  }
  // Approval is the point at which the selected local root becomes durable.
  if (auto saved = SaveSelectedConfig(context, next); !saved.has_value()) {
    start.error = std::move(saved.error());
    return start;
  }

  // execute_native_setup (setup.rs:820-920).
  const NativeAvailability availability = NativeAvailabilityNow(context.prefix);
  if (!availability.source) {
    start.error = availability.reason.value_or(kNoNativePackage);
    return start;
  }
  const PackageSource& source = *availability.source;
  NativeInstall& install = start.install;
  install.from_source = source.kind == PackageSourceKind::kCheckout;
  install.prefix = context.prefix;
  install.runtime_root = NativeRuntimeRoot(next, RootDirFor(context, next));
  install.engine_health_url = MagicianHealthUrl(next);

  SystemHostTools host;
  if (auto installed = InstallHostPrerequisites(
          host, SetupPlacement::kNativeInstall,
          [&emit](double progress, std::string_view message) {
            Progress(emit, SetupStep::kInstallingPrerequisites, progress,
                     message);
          });
      !installed.has_value()) {
    start.error = Fail(emit, std::move(installed.error()));
    return start;
  }

  Progress(emit, SetupStep::kInstallingBackend, 0.2,
           install.from_source
               ? "Building and installing from the source checkout. Build "
                 "output is in the data folder's logs/source-install.log…"
               : "Verifying and installing the native backend package…");
  const base::FilePath log =
      install.runtime_root.Append("logs").Append("source-install.log");
  base::expected<PackageManifest, std::string> package = InstallPackage(
      source, install.runtime_root, install.prefix,
      [&emit, &log](base::TimeDelta elapsed) {
        Progress(emit, SetupStep::kInstallingBackend, 0.2,
                 base::StrCat({"Building the source checkout (",
                               base::NumberToString(elapsed.InMinutes()),
                               " min elapsed). Output: ", log.value()}));
      });
  if (!package.has_value()) {
    start.error = Fail(emit, std::move(package.error()));
    return start;
  }
  install.package_version = std::move(package->version);

  Progress(emit, SetupStep::kCreatingDataDirs, 0.55,
           "Preparing the backend data folder without replacing existing "
           "files…");
  if (!base::CreateDirectory(install.runtime_root)) {
    start.error = Fail(emit, "Could not prepare the runtime data folder");
    return start;
  }

  Progress(emit, SetupStep::kRegisteringService, 0.7,
           "Registering and starting the backend service…");
  SystemNativeServiceTools tools;
  if (auto started =
          PrepareRuntimeAndStart(tools, install.prefix, install.runtime_root,
                                 context.facts.home, geteuid());
      !started.has_value()) {
    start.error = Fail(emit, std::move(started.error()));
    return start;
  }

  Progress(emit, SetupStep::kWaitingForHealth, 0.85,
           "Waiting for the native backend to become healthy…");
  return start;
}

SetupResult FinishNativeSetup(const NativeInstall& install,
                              const PreExistingState& pre_existing,
                              const SetupEmitter& emit) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (install.from_source) {
    ToolOptions options;
    // bind_runtime_root (runtime_paths.rs:12-15).
    options.environment["MAGICIAN_ROOT_DIR"] = install.runtime_root.value();
    options.new_process_group = true;
    const ToolResult result =
        RunToolWith(base::FilePath(kBashPath), SourceVerifyArgs(install.prefix),
                    kSourceVerifyTimeout, options);
    if (!result.launched) {
      return base::unexpected("Could not verify source installation");
    }
    if (!result.success()) {
      std::string_view detail = FirstLine(result.out);
      if (result.timed_out) {
        detail = "timed out after 5 minutes";
      }
      return base::unexpected(Fail(
          emit, base::StrCat({"Source installation is not ready: ", detail})));
    }
  }
  const base::FilePath home = HomeDirectory();
  if (!BrowserOwnsRuntimeLifecycle(SupportDirectory(home))) {
    return base::unexpected(Fail(emit, kNotOwnerText));
  }
  if (auto written = WriteInstallManifest(
          InstallManifestPath(home),
          NativeInstallManifest(Iso8601(base::Time::Now()), install.prefix,
                                install.package_version, pre_existing,
                                install.runtime_root));
      !written.has_value()) {
    return base::unexpected(std::move(written.error()));
  }
  Progress(emit, SetupStep::kReady, 1.0, "Magican is ready!");
  return base::Value();
}

}  // namespace magican::runtime
