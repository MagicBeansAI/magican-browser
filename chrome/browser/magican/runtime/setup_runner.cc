// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/setup_runner.h"

#include <unistd.h>

#include <array>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "base/threading/platform_thread.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "chrome/browser/magican/runtime/container_create.h"
#include "chrome/browser/magican/runtime/container_runtime.h"
#include "chrome/browser/magican/runtime/host_prerequisites.h"
#include "chrome/browser/magican/runtime/launch_agent_mac.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "chrome/browser/magican/runtime/native_package.h"
#include "chrome/browser/magican/runtime/native_service.h"
#include "chrome/browser/magican/runtime/runtime_facts.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/setup_runner_internal.h"
#include "chrome/browser/magican/runtime/tool_runner.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "chrome/browser/magican/settings/settings_store.h"

namespace magican::runtime {
namespace {

constexpr char kNoNativePackage[] =
    "No compatible native Magican backend package is available";
// docker info's limit in is_available (container/docker.rs:67-78). Apple's
// checks have none in Tauri.
constexpr base::TimeDelta kDockerInfoTimeout = base::Seconds(5);
constexpr base::TimeDelta kProbeTimeout = base::Seconds(10);

struct Context {
  RuntimeFacts facts;
  base::FilePath support;
  base::FilePath prefix;
};

Context ContextFor(const RuntimeFacts& facts) {
  Context context;
  context.facts = facts;
  context.support = SupportDirectory(context.facts.home);
  context.prefix = InstallPrefix(context.facts.home);
  return context;
}

Context ReadContext() {
  return ContextFor(ReadRuntimeFacts());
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

// The setup fields of `next` (SetupConfigEdits) on magician.toml as it is
// now, under the lock the settings socket holds, checked as G2's band-1
// writer checks a document. With `write`, saved through that writer;
// without, nothing is written and only the save's refusal is returned.
base::expected<void, std::string> EditSetupFields(const Context& context,
                                                  const RuntimeConfig& next,
                                                  bool write) {
  const base::FilePath path =
      settings::ConfigPathForHome(context.facts.home, "macos");
  if (path.empty()) {
    return base::unexpected("Could not locate magician.toml");
  }
  base::AutoLock lock(settings::ConfigFileLock());
  const base::expected<std::string, settings::DocumentError> current =
      settings::ReadConfigFile(path);
  base::expected<settings::DocumentResult, settings::DocumentError> saved =
      current.and_then(&settings::SettingsForCaller)
          .and_then([&next](const std::string& caller) {
            return settings::EditSettingsFields(caller, SetupConfigEdits(next));
          })
          .and_then([&path, &current, write](const std::string& edited) {
            // ConfigFileLock() is SettingsWriteLock(), held from the read
            // to the write and not recursive: the write arm must be
            // SetDocumentLocked, never SetDocument (compose plan T-6).
            return write ? settings::SetDocumentLocked(
                               path, edited, settings::InstalledSpeechHelper())
                         : settings::ApplySetSettings(
                               *current, edited,
                               settings::InstalledSpeechHelper());
          });
  if (!saved.has_value()) {
    return base::unexpected(
        base::StrCat({"Could not save magician.toml: ",
                      settings::DocumentErrorText(saved.error())}));
  }
  return base::ok();
}

// The setup fields of magician.toml (SetupConfigEdits) through G2's band-1
// writer, for A's ClearSavedLanOptIn (uninstall).
base::expected<void, std::string> SaveSetupFields(const Context& context,
                                                  const RuntimeConfig& next) {
  // Checked again here: the owner may have changed during the health waits
  // since the command was admitted (self r1 m5).
  if (!BrowserOwnsRuntimeLifecycle(context.support)) {
    return base::unexpected(kNotOwnerText);
  }
  return EditSetupFields(context, next, /*write=*/true);
}

// Every refusal SaveSelectedConfig can give before it writes, without
// writing anything: the owner, a magician.toml the writer would refuse, and
// an onboarding.json that cannot be read or parsed. Setup checks this
// before anything of the selection runs, so the save at the end refuses
// only on a write failure or a change made meanwhile (C1, 3 Dec 05:40).
base::expected<void, std::string> CheckSelectedConfig(
    const Context& context,
    const RuntimeConfig& next) {
  if (!BrowserOwnsRuntimeLifecycle(context.support)) {
    return base::unexpected(kNotOwnerText);
  }
  if (auto edited = EditSetupFields(context, next, /*write=*/false);
      !edited.has_value()) {
    return edited;
  }
  base::expected<std::string, std::string> onboarding =
      OnboardingMarkedIncomplete(context.support, EngineBaseUrl(next));
  if (!onboarding.has_value()) {
    return base::unexpected(std::move(onboarding.error()));
  }
  return base::ok();
}

// save_selected_config (setup.rs:482-491). launch_at_login is Tauri's until
// P2-12 (C1 Q3). onboarding.json's new text is read first, so a file it
// cannot parse refuses before magician.toml is written; after that, only a
// failed write of onboarding.json leaves magician.toml saved without it.
base::expected<void, std::string> SaveSelectedConfig(
    const Context& context,
    const RuntimeConfig& next) {
  // Checked again here: the owner may have changed during the health waits
  // since the command was admitted (self r1 m5), or during the install.
  if (!BrowserOwnsRuntimeLifecycle(context.support)) {
    return base::unexpected(kNotOwnerText);
  }
  base::expected<std::string, std::string> onboarding =
      OnboardingMarkedIncomplete(context.support, EngineBaseUrl(next));
  if (!onboarding.has_value()) {
    return base::unexpected(std::move(onboarding.error()));
  }
  if (auto saved = EditSetupFields(context, next, /*write=*/true);
      !saved.has_value()) {
    return saved;
  }
  return WriteOnboardingState(context.support, *onboarding);
}

// The LAN opt-in only for a managed container that is already installed
// and running (C2 review I-4), whatever magician.toml already says (C2 swap
// r1 I-2: a value saved before an uninstall or a removed container must
// not share a fresh install), and only while this Mac's server answers the
// owner-only settings read with the stored signed-in session (C1, 3 Dec:
// LanOwnerRefusal, beside the Run page's own brokered read). A first
// install is always on this Mac only. Turning the opt-in off needs
// nothing. nullopt when the selection may go ahead.
std::optional<std::string> LanOptInRefusal(const Context& context,
                                           const RuntimeConfig& next,
                                           ContainerSetupHost& system) {
  if (!next.expose_lan) {
    return std::nullopt;
  }
  // Only onto the running server's own identity: the same effective data
  // folder. A share asked onto another one is refused, never dropped
  // (Opus r2 I-2; C1, 3 Dec, C2 re-check N-1).
  if (std::optional<std::string> refusal = LanIdentityRefusal(
          context.facts.config, next, [&context](const RuntimeConfig& config) {
            return RootDirFor(context, config);
          })) {
    return refusal;
  }
  if (CurrentSetupPlacement(context.facts.config,
                            context.facts.installed_by_desktop) !=
      SetupPlacement::kManagedContainer) {
    return std::string(kLanNeedsInstalledServerText);
  }
  const ContainerTool tool = system.DetectTool();
  const std::unique_ptr<ContainerCli> cli =
      system.MakeCli(tool, system.ToolProgram(tool));
  const base::expected<ContainerStatus, std::string> status =
      InspectContainer(*cli, context.facts.config.container_name);
  if (!status.has_value() || *status != ContainerStatus::kRunning) {
    return std::string(kLanNeedsInstalledServerText);
  }
  // C1, 3 Dec 06:10: the running container must mount the folder being
  // shared, before any owner read or bearer.
  if (std::optional<std::string> refusal = ShareDataMountRefusal(
          *cli, context.facts.config.container_name,
          ManagedContainerDataDir(next, context.facts.home))) {
    return refusal;
  }
  // The running server's own origin: the current config's. `next` shares
  // only on the same effective data folder (above), so it is this server's
  // identity the read proves. The bearer goes to 127.0.0.1 only
  // when our own container answers there (C2 re-check N-5). Its record
  // refusals keep the restart advice here (C1, 3 Dec 11:05).
  if (std::optional<std::string> refusal =
          OwnerReadLoopbackRefusal(*cli, context.facts.config, system.ports(),
                                   OwnerReadSite::kRunSetup)) {
    return refusal;
  }
  return LanOwnerRefusal(context.facts.config, system.broker());
}

// apply_setup_selection's managed container branch (setup.rs:332-359) and
// check_and_request_consent (:711-815).
void ContainerConsent(const Context& context,
                      const RuntimeConfig& next,
                      const SetupEmitter& emit,
                      ApplyStart& start) {
  const ContainerTool tool = DetectContainerTool();
  SystemContainerCli cli(tool, ResolveToolProgram(tool));
  bool replace = false;
  bool pending_share = false;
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
    // The opt-in saved, but the running container still on loopback (a
    // recreate that did not finish): sharing again recreates it in one
    // consent (C2 swap r1 M-1, kRunningNotSharedYetError's remedy).
    if (!replace && *status == ContainerStatus::kRunning && next.expose_lan &&
        ReadPublishedPorts(cli, next.container_name, ContainerPublishes(next))
                .state == PublishedPorts::kNotCovered) {
      replace = true;
      pending_share = true;
    }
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
  // A change of the LAN opt-in is said in so many words (P4-setup-split),
  // and so is sharing a container whose recreate did not finish.
  RuntimeConfig before = context.facts.config;
  before.expose_lan = before.expose_lan && !pending_share;
  if (std::optional<std::string> lan = LanConsentLine(before, next)) {
    plan.summary.push_back(std::move(*lan));
  }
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
  // Moving off the managed container ends its LAN opt-in (C2 swap r1 M-9).
  if (std::optional<std::string> lan =
          LanConsentLine(context.facts.config, next)) {
    plan.summary.push_back(std::move(*lan));
  }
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

class SystemContainerSetupHost : public ContainerSetupHost {
 public:
  explicit SystemContainerSetupHost(CredentialBroker broker);
  ~SystemContainerSetupHost() override;

  HostTools& host_tools() override { return host_; }
  PortOps& ports() override { return ports_; }
  ContainerTool DetectTool() override { return DetectContainerTool(); }
  base::FilePath ToolProgram(ContainerTool tool) override {
    return ResolveToolProgram(tool);
  }
  std::unique_ptr<ContainerCli> MakeCli(
      ContainerTool tool,
      const base::FilePath& program) override {
    return std::make_unique<SystemContainerCli>(tool, program);
  }
  base::expected<ManagedContainerKeys, std::string> ReadKeys(
      const base::FilePath& home) override {
    return ReadManagedContainerKeys(home);
  }
  base::expected<std::unique_ptr<ContainerCreateStage>, std::string> Stage(
      ContainerCli& cli,
      const base::FilePath& program,
      const RuntimeConfig& config,
      const base::FilePath& home,
      const ManagedContainerKeys& keys) override {
    return StageManagedContainerCreate(cli, program, config, home, keys);
  }
  // SystemContainerCreateHost::Pause's sleep.
  void Pause(base::TimeDelta delay) override {
    base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
    base::PlatformThread::Sleep(delay);
  }
  const CredentialBroker& broker() override { return broker_; }

 private:
  SystemHostTools host_;
  SystemPortOps ports_;
  const CredentialBroker broker_;
};

SystemContainerSetupHost::SystemContainerSetupHost(CredentialBroker broker)
    : broker_(std::move(broker)) {}
SystemContainerSetupHost::~SystemContainerSetupHost() = default;

// Failed, then the same error, as `inspect_err(emit Failed)` does.
std::string Fail(const SetupEmitter& emit, std::string error) {
  EmitSetupFailed(emit, error);
  return error;
}

// Failed(error) with Tauri's longer message for the step, then the error.
std::string FailWith(const SetupEmitter& emit,
                     std::string error,
                     std::string_view prefix) {
  EmitSetupFailed(emit, error, base::StrCat({prefix, error}));
  return error;
}

// ensure_data_dirs (config.rs:1136-1152): the support folder and its
// config, logs and data folders.
base::expected<void, std::string> EnsureDataDirs(
    const base::FilePath& support) {
  for (const base::FilePath& dir :
       {support, support.Append("config"), support.Append("logs"),
        support.Append("data")}) {
    if (!base::CreateDirectory(dir)) {
      return base::unexpected(base::StrCat({"Failed to create ", dir.value()}));
    }
  }
  return base::ok();
}

// execute_setup (setup.rs:981-1190) up to the health wait: host
// prerequisites, the runtime install, the image pull, the data folders,
// then the container: replaced when the page asked and it exists, started
// when stopped, created when missing (CreateManagedContainer, with
// [api_keys] in a private env-file only). A failing step emits Failed.
// Every step works from `next`, the selection in memory: magician.toml is
// not saved yet (approve_setup saves it first; the browser saves it once
// this has succeeded, C1, 3 Dec 05:40), and nothing here reads it except
// for [api_keys], which the selection does not change. `start.container`
// is set only on success.
void ExecuteContainerSetup(const Context& context,
                           const RuntimeConfig& next,
                           bool replace_existing_container,
                           ContainerSetupHost& system,
                           const SetupEmitter& emit,
                           ApproveStart& start) {
  HostTools& host = system.host_tools();
  if (auto installed = InstallHostPrerequisites(
          host, SetupPlacement::kManagedContainer,
          [&emit](double progress, std::string_view message) {
            Progress(emit, SetupStep::kInstallingPrerequisites, progress,
                     message);
          });
      !installed.has_value()) {
    start.error = Fail(emit, std::move(installed.error()));
    return;
  }

  const ContainerTool tool = system.DetectTool();
  const std::string_view runtime_name = ContainerToolName(tool);
  base::FilePath program = system.ToolProgram(tool);
  if (!ContainerRuntimeAvailable(*system.MakeCli(tool, program))) {
    Progress(emit, SetupStep::kInstallingRuntime, 0.1,
             base::StrCat({"Installing ", runtime_name, " runtime..."}));
    base::expected<base::FilePath, std::string> installed =
        InstallContainerRuntime(
            tool, host, context.support,
            [&emit](double progress, std::string_view message) {
              Progress(emit, SetupStep::kInstallingRuntime,
                       0.1 + progress * 0.2, message);
            });
    if (!installed.has_value()) {
      start.error =
          FailWith(emit, std::move(installed.error()), "Install failed: ");
      return;
    }
    program = std::move(*installed);
  }
  const std::unique_ptr<ContainerCli> owned_cli = system.MakeCli(tool, program);
  ContainerCli& cli = *owned_cli;

  // image_exists (docker.rs:180-188, apple.rs:249-261).
  if (!cli.Run({"image", "inspect", next.container_image}, kInspectTimeout)
           .success()) {
    Progress(emit, SetupStep::kPullingImage, 0.35,
             base::StrCat({"Pulling ", next.container_image, "..."}));
    if (ContainerResult pulled = PullContainerImage(
            cli, next.container_image,
            [&emit](double progress, std::string_view message) {
              Progress(emit, SetupStep::kPullingImage, 0.35 + progress * 0.25,
                       message);
            });
        !pulled.has_value()) {
      start.error = FailWith(emit, std::move(pulled.error()), "Pull failed: ");
      return;
    }
  }

  Progress(emit, SetupStep::kCreatingDataDirs, 0.6,
           "Creating data directories...");
  if (auto made = EnsureDataDirs(context.support); !made.has_value()) {
    start.error = FailWith(emit, std::move(made.error()),
                           "Failed to create directories: ");
    return;
  }

  const base::FilePath data_dir =
      ManagedContainerDataDir(next, context.facts.home);
  // should_supervise_local_engine (engine_roots/mod.rs:109-111).
  if (!IsRemoteEngine(next)) {
    Progress(emit, SetupStep::kStartingContainer, 0.7, "Starting container...");
    const base::expected<ContainerStatus, std::string> inspected =
        InspectContainer(cli, next.container_name);
    if (!inspected.has_value()) {
      // Tauri returns this without Failed (setup.rs:1106-1110).
      start.error = base::StrCat(
          {"Failed to inspect the backend container: ", inspected.error()});
      return;
    }
    ContainerStatus status = *inspected;
    const bool will_replace =
        replace_existing_container && status != ContainerStatus::kNotFound;
    PortOps& ports = system.ports();
    const std::array<ContainerPublish, 2> publishes = ContainerPublishes(next);
    // A port the probe cannot check (C1, 3 Dec 00:05) would fail the
    // pre-flight after the rm: a replace is refused before anything is
    // staged, stopped or removed, so the old container stays. No settle:
    // it may hold the ports. A create alone is refused here too, before
    // [api_keys] is read and the create staged, which may run the keyring
    // and writes an env-file holding the keys (X3 x3fix-eacces r1 m1); its
    // pre-flight below would refuse the same port.
    if (will_replace || status == ContainerStatus::kNotFound) {
      if (const std::optional<uint16_t> unknown =
              ports.FirstUnknown(publishes)) {
        start.error = Fail(emit, CantCheckPortError(*unknown));
        return;
      }
    }
    // [api_keys] is read and checked for the env-file before anything
    // changes whenever a create follows, so a value the browser refuses
    // never costs a working container (self r1 I2). Tauri's keys cannot
    // fail; its create reads them after the removal.
    //
    // Then the whole create is staged while the old container is intact
    // (X1 r2 I2): custody, mounts and the candidate image
    // (setup.rs:1112-1120), and the env-file written, checked and synced.
    // A failure up to here destroys nothing. `stage` removes the env-file
    // on every return below.
    std::unique_ptr<ContainerCreateStage> stage;
    if (will_replace || status == ContainerStatus::kNotFound) {
      base::expected<ManagedContainerKeys, std::string> read =
          system.ReadKeys(context.facts.home);
      if (!read.has_value()) {
        start.error = FailWith(emit, std::move(read.error()),
                               "Failed to start container: ");
        return;
      }
      // Again right before the stage, as RecreateContainer checks (X3 r6;
      // C1, 3 Dec 04:30): the read takes time, and a port that cannot be
      // checked by now is refused before anything is staged or removed.
      if (const std::optional<uint16_t> unknown =
              ports.FirstUnknown(publishes)) {
        start.error = Fail(emit, CantCheckPortError(*unknown));
        return;
      }
      base::expected<std::unique_ptr<ContainerCreateStage>, std::string>
          staged = system.Stage(cli, program, next, context.facts.home, *read);
      if (!staged.has_value()) {
        // A replace's preflight failure is Failed without the create's
        // prefix, as Tauri's keyring check before the removal.
        start.error = will_replace ? Fail(emit, std::move(staged.error()))
                                   : FailWith(emit, std::move(staged.error()),
                                              "Failed to start container: ");
        return;
      }
      stage = std::move(*staged);
    }
    if (will_replace) {
      // And once more right before the stop and removal: the stage may
      // wait on the keyring, Apple container's system or an administrator
      // prompt. A refusal here drops the stage, its env-file included, and
      // the old container stays. The pre-flight below, after the removal,
      // still refuses a port that turns uncheckable after this check.
      if (const std::optional<uint16_t> unknown =
              ports.FirstUnknown(publishes)) {
        start.error = Fail(emit, CantCheckPortError(*unknown));
        return;
      }
      // The owner, again right before the stop and removal: the pull and
      // the stage take time, and another owner's container must not be
      // replaced (self txn r1 m2). The old container stays.
      if (!BrowserOwnsRuntimeLifecycle(context.support)) {
        start.error = Fail(emit, kNotOwnerText);
        return;
      }
      // The old container's environment holds its keys, so its stop and
      // removal report fixed texts (X1 r2 I1).
      if (ContainerResult removed =
              RemoveContainerForReplace(cli, next.container_name, status);
          !removed.has_value()) {
        start.error = Fail(emit, std::move(removed.error()));
        return;
      }
      system.Pause(base::Milliseconds(500));
      status = ContainerStatus::kNotFound;
    }
    switch (status) {
      case ContainerStatus::kRunning: {
        // Its own record must publish the configured ports (C1 15:30, self
        // c1-1530 r1 I1), and a loopback publish it serves only on every
        // interface needs 127.0.0.1 itself free (C1 20:50, self c1-1530 r2
        // m2); otherwise setup fails with the fixed text. Nothing is
        // offered for freeing.
        ContainerStartResult held =
            CheckRunningContainerPorts(cli, next, ports);
        if (!held.result.has_value()) {
          start.error = Fail(emit, std::move(held.result.error()));
          return;
        }
        break;
      }
      case ContainerStatus::kRestarting:
        break;
      case ContainerStatus::kStopped: {
        // The port pre-flight first (C1 12:25 and 15:30): the container is
        // stopped, so a host port still held after the settle is another
        // app's, unless the managed container runs again by now with the
        // configured ports (already_running): then nothing is started.
        ContainerStartResult preflight = PreflightPorts(cli, next, ports);
        if (!preflight.result.has_value()) {
          start.error = Fail(emit, std::move(preflight.result.error()));
          return;
        }
        if (preflight.already_running) {
          break;
        }
        // start_existing (docker.rs:57-61, apple.rs:336-340). Its
        // environment holds the keys, so a failure is a fixed text (self
        // x1r2 m1).
        const ToolResult started = cli.Run(
            StartExistingArgs(next.container_name), kContainerCommandTimeout);
        if (!started.success()) {
          start.error = Fail(
              emit, KeyedContainerFailure("Starting the container", started,
                                          kContainerCommandTimeout));
          return;
        }
        break;
      }
      case ContainerStatus::kNotFound: {
        // A create, or a replace whose old container this step removed:
        // the port pre-flight (C1 12:25 and 15:30). Tauri's "Local backend
        // port(s) ... are already in use" text is now the fixed one. As in
        // Tauri, setup frees no holder. The managed container running by
        // now with the configured ports (already_running) is not created
        // again; the stage is dropped.
        ContainerStartResult preflight = PreflightPorts(cli, next, ports);
        if (!preflight.result.has_value()) {
          start.error = Fail(emit, std::move(preflight.result.error()));
          return;
        }
        if (preflight.already_running) {
          break;
        }
        // Staged above: a missing container, or one this step removed.
        CHECK(stage);
        // And right before `run` (self txn r1 m2).
        if (!BrowserOwnsRuntimeLifecycle(context.support)) {
          start.error = Fail(emit, kNotOwnerText);
          return;
        }
        if (ContainerResult created = stage->Run(cli); !created.has_value()) {
          start.error = FailWith(emit, std::move(created.error()),
                                 "Failed to start container: ");
          return;
        }
        break;
      }
    }
  }

  ContainerInstall& install = start.container.emplace();
  install.runtime_name = std::string(runtime_name);
  install.image = next.container_image;
  install.name = next.container_name;
  install.data_dir = data_dir;
  install.engine_health_url = MagicianHealthUrl(next);
}

}  // namespace

base::expected<void, std::string> ClearSavedLanOptIn() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const Context context = ReadContext();
  if (!context.facts.config.expose_lan) {
    return base::ok();
  }
  RuntimeConfig next = context.facts.config;
  next.expose_lan = false;
  return SaveSetupFields(context, next);
}

void EmitSetupFailed(const SetupEmitter& emit, const std::string& error) {
  emit.Run(kSetupProgressEvent, base::Value(SetupFailedValue(error)));
}

void EmitSetupFailed(const SetupEmitter& emit,
                     const std::string& error,
                     std::string_view message) {
  emit.Run(kSetupProgressEvent, base::Value(SetupFailedValue(error, message)));
}

ContainerInstall::ContainerInstall() = default;
ContainerInstall::ContainerInstall(const ContainerInstall&) = default;
ContainerInstall::ContainerInstall(ContainerInstall&&) = default;
ContainerInstall& ContainerInstall::operator=(const ContainerInstall&) =
    default;
ContainerInstall& ContainerInstall::operator=(ContainerInstall&&) = default;
ContainerInstall::~ContainerInstall() = default;

ApproveStart::ApproveStart() = default;
ApproveStart::ApproveStart(ApproveStart&&) = default;
ApproveStart& ApproveStart::operator=(ApproveStart&&) = default;
ApproveStart::~ApproveStart() = default;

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
                           const SetupEmitter& emit,
                           const CredentialBroker& broker) {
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
    case SetupPlacement::kManagedContainer: {
      SystemContainerSetupHost system(broker);
      if (std::optional<std::string> refusal =
              LanOptInRefusal(context, start.config, system)) {
        start.result = base::unexpected(std::move(*refusal));
        break;
      }
      ContainerConsent(context, start.config, emit, start);
      break;
    }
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
                               const SetupEmitter& emit,
                               const CredentialBroker& broker) {
  SystemContainerSetupHost system(broker);
  return StartApproveSetupWith(args, emit, ReadRuntimeFacts(), system);
}

ApproveStart StartApproveSetupWith(const ApproveSetupArgs& args,
                                   const SetupEmitter& emit,
                                   const RuntimeFacts& facts,
                                   ContainerSetupHost& system) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  ApproveStart start;
  const Context context = ContextFor(facts);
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
    case SetupPlacement::kNativeInstall:
      break;
  }
  // The selection is one transaction (C1, 3 Dec 05:40): every refusal
  // leaves magician.toml and onboarding.json as they were. Approval runs
  // in three parts:
  //   1. The checks that need nothing run, here: the owner, the selection
  //      and its placement above, the selection's ports, and the save's
  //      own refusals. Any further check of that kind goes here too.
  //   2. The install, from `next` in memory: every step that can refuse
  //      or fail later (the pull, the key read, the stage, a held or
  //      uncheckable port, `run`, the native service's start) comes
  //      before the save.
  //   3. The save, once, as the last step that can refuse. The health
  //      waits come after it: by then the selection runs, so a timeout
  //      does not take it back.
  // So a failure after a replace's removal (its pre-flight or `run`)
  // leaves the old magician.toml with no container; a later start
  // creates it again from that configuration.
  //
  // A port of the selection the probe cannot check (C1, 3 Dec 00:05) is
  // refused before anything runs, with the container step's text and
  // Failed (X3 r6; C1, 3 Dec 04:30). Whether a create or replace follows
  // is known only after the container step's inspect, so every managed
  // approval is checked; a stopped container's start would refuse the same
  // port in its pre-flight. No settle, and a held port is left to the
  // pre-flights, as before: the managed container may hold it. The
  // container step checks again before the key read, after it, and before
  // a removal.
  //
  // Part 1. The LAN gate first: a policy refusal, so a refused share
  // probes no port and saves nothing. Checked again at approval: the
  // container may have stopped or gone since the consent step. No lock is
  // held: the owner read is blocking network I/O (N-6).
  if (std::optional<std::string> refusal =
          LanOptInRefusal(context, next, system)) {
    start.error = std::move(*refusal);
    return start;
  }
  if (args.selection.placement == SetupPlacement::kManagedContainer &&
      !IsRemoteEngine(next)) {
    if (const std::optional<uint16_t> unknown =
            system.ports().FirstUnknown(ContainerPublishes(next))) {
      start.error = Fail(emit, CantCheckPortError(*unknown));
      return start;
    }
  }
  // The save's own refusals, without writing: a magician.toml or
  // onboarding.json the save would refuse never costs the old container.
  if (auto savable = CheckSelectedConfig(context, next); !savable.has_value()) {
    start.error = std::move(savable.error());
    return start;
  }
  if (args.selection.placement == SetupPlacement::kManagedContainer) {
    ExecuteContainerSetup(context, next, args.replace_existing_container,
                          system, emit, start);
    if (start.error) {
      return start;
    }
    // Approval is the point at which the selected local root becomes
    // durable: here, once the container serves the selection. A failure
    // leaves it running beside the old magician.toml, which the fixed text
    // says (self txn r1 m1).
    if (!SaveSelectedConfig(context, next).has_value()) {
      start.container.reset();
      start.error = Fail(emit, kSetupSaveFailedText);
      return start;
    }
    Progress(emit, SetupStep::kWaitingForHealth, 0.85,
             "Waiting for the backend to become healthy...");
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

  // The owner, again right before the service is registered and started:
  // the package install takes time (self txn r1 m2).
  if (!BrowserOwnsRuntimeLifecycle(context.support)) {
    start.error = Fail(emit, kNotOwnerText);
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
  // The selection's one save, as for the container above.
  if (!SaveSelectedConfig(context, next).has_value()) {
    start.error = Fail(emit, kSetupSaveFailedText);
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
  Progress(emit, SetupStep::kReady, 1.0, "Magican on this Mac is ready.");
  return base::Value();
}

SetupResult FinishContainerSetup(const ContainerInstall& install,
                                 const PreExistingState& pre_existing,
                                 const SetupEmitter& emit) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::FilePath home = HomeDirectory();
  if (!BrowserOwnsRuntimeLifecycle(SupportDirectory(home))) {
    return base::unexpected(Fail(emit, kNotOwnerText));
  }
  SystemHostTools host;
  const base::FilePath brew = FindBrewPath(host);
  // A failed write is only logged by Tauri (setup.rs:1253-1255); the browser
  // logs nothing and carries on.
  std::ignore = WriteInstallManifest(
      InstallManifestPath(home),
      ContainerInstallManifest(Iso8601(base::Time::Now()), install.runtime_name,
                               install.image, install.name, pre_existing,
                               !brew.empty() && VersionOk(brew),
                               install.data_dir));
  Progress(emit, SetupStep::kReady, 1.0, "Magican on this Mac is ready.");
  return base::Value();
}

}  // namespace magican::runtime
