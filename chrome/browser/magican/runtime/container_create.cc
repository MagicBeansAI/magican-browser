// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/container_create.h"

#include <array>
#include <initializer_list>
#include <map>
#include <memory>
#include <utility>

#include "base/check.h"
#include "base/environment.h"
#include "base/files/file_enumerator.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/notreached.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "base/task/thread_pool.h"
#include "base/thread_annotations.h"
#include "base/threading/platform_thread.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/types/pass_key.h"
#include "chrome/browser/magican/runtime/container_api_keys.h"
#include "chrome/browser/magican/runtime/container_create_internal.h"
#include "chrome/browser/magican/runtime/container_env_file.h"
#include "chrome/browser/magican/runtime/container_keyring.h"
#include "chrome/browser/magican/runtime/container_update.h"
#include "chrome/browser/magican/runtime/container_update_internal.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "chrome/browser/magican/runtime/native_service.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/setup_plan.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "chrome/browser/magican/settings/settings_store.h"

namespace magican::runtime {
namespace {

// container/mod.rs:59.
constexpr char kDockerContainerHost[] = "host.docker.internal";
// container/mod.rs:142-145.
constexpr char kHostGatewayUrl[] = "http://127.0.0.1:3017";
// recreate_container_inner and execute_setup wait this long after a stop
// (commands.rs:1895, setup.rs:1135).
constexpr base::TimeDelta kAfterRemovePause = base::Milliseconds(500);
constexpr char kOsascript[] = "/usr/bin/osascript";
// colima_program (docker.rs:474-485).
constexpr std::array<std::string_view, 2> kColimaPaths = {
    "/opt/homebrew/bin/colima", "/usr/local/bin/colima"};

ContainerResult RunOrFail(ContainerCli& cli,
                          const std::vector<std::string>& args,
                          base::TimeDelta timeout) {
  const ToolResult result = cli.Run(args, timeout);
  if (!result.success()) {
    return base::unexpected(
        ToolCommandFailure(cli.tool(), args, result, timeout));
  }
  return base::ok();
}

void NoProgress(double, std::string_view) {}

// A path the administrator shell command can carry unquoted.
bool IsPlainPath(const base::FilePath& path) {
  if (!path.IsAbsolute()) {
    return false;
  }
  for (const char c : path.value()) {
    if (!base::IsAsciiAlphaNumeric(c) && c != '/' && c != '.' && c != '_' &&
        c != '-' && c != '+') {
      return false;
    }
  }
  return true;
}

// host_service_dns_is_configured (apple.rs:102-118).
base::expected<bool, std::string> HostDnsConfigured(ContainerCli& cli) {
  const ToolResult result =
      cli.Run({"system", "dns", "list", "--quiet"}, kInspectTimeout);
  if (!result.launched || result.timed_out) {
    return base::unexpected(std::string(
        "Failed to inspect Apple Container DNS domains: the program could not "
        "be started or did not finish"));
  }
  if (result.exit_code != 0) {
    return base::unexpected(
        base::StrCat({"Failed to inspect Apple Container DNS domains: ",
                      FirstLine(result.err)}));
  }
  return DnsDomainListContains(result.out, kAppleContainerHost);
}

}  // namespace

// The create path's key to the [api_keys] reader (self r1 I3): the only
// production holder of ContainerApiKeysReadKey. Not in an anonymous
// namespace, because container_api_keys.h names this class.
class ContainerCreateKeyAccess {
 public:
  // The keys from magician.toml at ConfigPathForHome(home), read under
  // settings::ConfigFileLock(), with the env-file's checks applied (self r1
  // I2). Blocking.
  static base::expected<ContainerApiKeys, std::string> ReadManaged(
      const base::FilePath& home);

  static ManagedContainerKeys Wrap(ContainerApiKeys keys) {
    return ManagedContainerKeys(
        std::make_unique<ContainerApiKeys>(std::move(keys)));
  }

  static const ContainerApiKeys& Open(const ManagedContainerKeys& keys) {
    // Only a moved-from object has none.
    CHECK(keys.keys_);
    return *keys.keys_;
  }
};

// static
base::expected<ContainerApiKeys, std::string>
ContainerCreateKeyAccess::ReadManaged(const base::FilePath& home) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::FilePath path = settings::ConfigPathForHome(home, "macos");
  if (path.empty()) {
    return base::unexpected(std::string("Could not locate magician.toml"));
  }
  const base::expected<std::string, settings::DocumentError> toml = [&path] {
    base::AutoLock lock(settings::ConfigFileLock());
    return settings::ReadConfigFile(path);
  }();
  if (!toml.has_value()) {
    return base::unexpected(
        base::StrCat({"Could not read magician.toml for the container's API "
                      "keys: ",
                      settings::DocumentErrorText(toml.error())}));
  }
  base::expected<ContainerApiKeys, std::string> keys =
      ReadContainerApiKeys(base::PassKey<ContainerCreateKeyAccess>(), *toml);
  if (!keys.has_value()) {
    return keys;
  }
  if (base::expected<std::string, std::string> checked =
          keys->EnvFileContents();
      !checked.has_value()) {
    return base::unexpected(std::move(checked.error()));
  }
  return keys;
}

ManagedContainerKeys::ManagedContainerKeys(
    std::unique_ptr<ContainerApiKeys> keys)
    : keys_(std::move(keys)) {}
ManagedContainerKeys::ManagedContainerKeys(ManagedContainerKeys&&) = default;
ManagedContainerKeys& ManagedContainerKeys::operator=(ManagedContainerKeys&&) =
    default;
ManagedContainerKeys::~ManagedContainerKeys() = default;

base::expected<ManagedContainerKeys, std::string> ReadManagedContainerKeys(
    const base::FilePath& home) {
  base::expected<ContainerApiKeys, std::string> keys =
      ContainerCreateKeyAccess::ReadManaged(home);
  if (!keys.has_value()) {
    return base::unexpected(std::move(keys.error()));
  }
  return ContainerCreateKeyAccess::Wrap(std::move(*keys));
}

ContainerCreateConfig::ContainerCreateConfig() = default;
ContainerCreateConfig::ContainerCreateConfig(const ContainerCreateConfig&) =
    default;
ContainerCreateConfig::ContainerCreateConfig(ContainerCreateConfig&&) = default;
ContainerCreateConfig& ContainerCreateConfig::operator=(
    const ContainerCreateConfig&) = default;
ContainerCreateConfig& ContainerCreateConfig::operator=(
    ContainerCreateConfig&&) = default;
ContainerCreateConfig::~ContainerCreateConfig() = default;

ContainerCreateConfig ContainerCreateConfigFor(const RuntimeConfig& config,
                                               const base::FilePath& data_dir) {
  ContainerCreateConfig create;
  create.image = config.container_image;
  create.name = config.container_name;
  create.data_dir = data_dir;
  create.magician_port = config.magician_port;
  create.magicutor_port = config.magicutor_port;
  create.expose_lan = config.expose_lan;
  create.cpu_cores = config.cpu_cores;
  create.memory_gb = config.memory_gb;
  create.host_gateway_enabled = config.host_gateway_enabled;
  return create;
}

std::string PublishSpec(const ContainerPublish& publish) {
  const std::string ports =
      base::StrCat({base::NumberToString(publish.host_port), ":",
                    base::NumberToString(publish.container_port)});
  return publish.address == PublishAddress::kLoopback
             ? base::StrCat({"127.0.0.1:", ports})
             : ports;
}

std::string CpuLimitText(double cpus) {
  return base::NumberToString(cpus);
}

std::vector<std::pair<std::string, std::string>> ContainerPlainEnv(
    ContainerTool tool,
    const ContainerCreateConfig& config) {
  std::vector<std::pair<std::string, std::string>> env = {
      {"MAGICIAN_ROOT_DIR", "/data"}};
  if (config.host_gateway_enabled) {
    env.emplace_back("MAGICIAN_HOST_GATEWAY_URL", kHostGatewayUrl);
  }
  env.emplace_back("MAGICIAN_CONTAINER_HOST",
                   tool == ContainerTool::kAppleContainer
                       ? kAppleContainerHost
                       : kDockerContainerHost);
  env.emplace_back("MAGICUTOR_TRUST_GATEWAY", "1");
  return env;
}

std::vector<std::string> ContainerRunArgs(
    ContainerTool tool,
    const ContainerCreateConfig& config,
    const std::vector<std::string>& keyring_args,
    const base::FilePath& env_file) {
  std::vector<std::string> args = {"run", "-d", "--name", config.name};
  if (tool == ContainerTool::kDocker) {
    args.push_back("--restart");
    args.push_back("unless-stopped");
  }
  args.insert(args.end(), keyring_args.begin(), keyring_args.end());
  for (const ContainerPublish& publish : ContainerPublishes(
           config.magician_port, config.magicutor_port, config.expose_lan)) {
    args.push_back("-p");
    args.push_back(PublishSpec(publish));
  }
  args.push_back("--cpus");
  args.push_back(CpuLimitText(config.cpu_cores));
  args.push_back("--memory");
  args.push_back(base::StrCat({base::NumberToString(config.memory_gb), "g"}));
  for (const auto& [name, value] : ContainerPlainEnv(tool, config)) {
    args.push_back("-e");
    args.push_back(base::StrCat({name, "=", value}));
  }
  if (!env_file.empty()) {
    args.push_back("--env-file");
    args.push_back(env_file.value());
  }
  args.push_back(config.image);
  return args;
}

bool DnsDomainListContains(std::string_view output, std::string_view expected) {
  for (std::string_view line : base::SplitStringPiece(
           output, "\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_ALL)) {
    if (line == expected) {
      return true;
    }
  }
  return false;
}

std::string AdminShellScript(std::string_view command,
                             std::string_view description) {
  const auto escape = [](std::string_view text) {
    std::string escaped(text);
    base::ReplaceSubstringsAfterOffset(&escaped, 0, "\\", "\\\\");
    base::ReplaceSubstringsAfterOffset(&escaped, 0, "\"", "\\\"");
    return escaped;
  };
  return base::StrCat({"do shell script \"", escape(command),
                       "\" with administrator privileges with prompt "
                       "\"Magican needs to ",
                       escape(description), "\""});
}

ContainerResult RunWithAdmin(
    base::FunctionRef<ToolResult(const std::string& script)> run_script,
    const base::FilePath& program,
    std::string_view program_label,
    std::string_view arguments,
    std::string_view description) {
  if (!IsPlainPath(program)) {
    return base::unexpected(
        base::StrCat({"Failed to ", description, ": the ", program_label,
                      " path cannot be passed to the administrator prompt"}));
  }
  // run_with_admin (container/mod.rs:349-380).
  const ToolResult admin = run_script(AdminShellScript(
      base::StrCat({program.value(), arguments}), description));
  if (admin.success()) {
    return base::ok();
  }
  if (admin.err.find("User canceled") != std::string::npos ||
      admin.err.find("-128") != std::string::npos) {
    return base::unexpected(base::StrCat(
        {"Cancelled by user. You can ", description, " manually."}));
  }
  std::string_view detail = FirstLine(admin.err);
  if (!admin.launched) {
    detail = "the administrator prompt could not be started";
  } else if (admin.timed_out) {
    detail = "the administrator prompt timed out";
  }
  return base::unexpected(
      base::StrCat({"Failed to ", description, ": ", detail}));
}

base::FilePath ColimaProgram(HostTools& tools) {
  for (std::string_view candidate : kColimaPaths) {
    if (tools.IsFile(base::FilePath(candidate))) {
      return base::FilePath(candidate);
    }
  }
  return FindProgramOnPath(tools, "colima");
}

SystemContainerCreateHost::SystemContainerCreateHost(base::FilePath program,
                                                     base::FilePath prefix,
                                                     base::FilePath support_dir)
    : program_(std::move(program)),
      prefix_(std::move(prefix)),
      support_dir_(std::move(support_dir)) {}

SystemContainerCreateHost::~SystemContainerCreateHost() = default;

base::FilePath SystemContainerCreateHost::ContainerProgram() {
  return program_;
}

base::expected<void, std::string> SystemContainerCreateHost::SeedRuntimeRoot(
    const base::FilePath& data_dir) {
  return SeedContainerRuntimeConfig(prefix_, data_dir);
}

base::expected<std::vector<std::string>, std::string>
SystemContainerCreateHost::PrepareKeyring(ContainerTool tool,
                                          const ContainerCreateConfig& config) {
  return PrepareContainerKeyring(tool, program_, config.data_dir, config.name,
                                 config.image);
}

void SystemContainerCreateHost::RemoveStaleEnvFiles() {
  if (!SweepStaleContainerEnvFiles(support_dir_)) {
    ScheduleContainerEnvSweep(support_dir_);
  }
}

base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
SystemContainerCreateHost::WriteEnvFile(std::string_view contents) {
  base::ScopedFD run = OpenCheckedRunDirectory(support_dir_);
  if (!run.is_valid()) {
    return base::unexpected(std::string(
        "The private run folder for the container's API keys is unavailable"));
  }
  // A removal that fails is retried under the lease once the create's
  // mutation has let it go (X1 r2 I3): after `run`, and also when the
  // write, sync or check fails and its cleanup cannot unlink what was
  // written, since the retry is installed before the file exists (X3 I3).
  return ContainerEnvFile::Create(
      std::move(run), support_dir_.Append("run"), contents,
      base::BindOnce(&ScheduleContainerEnvSweep, support_dir_));
}

namespace {

// The one retry chain of a support dir (self x1r2 m3). A request while it
// is pending tops it up instead of starting a second chain, so repeated
// failures never stack chains that each take the lease once a minute.
struct EnvSweepChain {
  bool pending = false;
  // Set by each request, cleared by each run: a request during a run keeps
  // the chain going even when that run had nothing left to retry.
  bool requested = false;
  // Runs left before the chain stops; each request resets it.
  int runs_left = 0;
  // Runs made in this process (ContainerEnvSweepRunsForTesting).
  int runs = 0;
};

struct EnvSweepChains {
  base::Lock lock;
  std::map<base::FilePath, EnvSweepChain> chains GUARDED_BY(lock);
};

EnvSweepChains& Chains() {
  static base::NoDestructor<EnvSweepChains> chains;
  return *chains;
}

void PostContainerEnvSweep(base::FilePath support_dir);

void SweepAndMaybeRetry(base::FilePath support_dir) {
  EnvSweepChains& chains = Chains();
  {
    base::AutoLock lock(chains.lock);
    EnvSweepChain& chain = chains.chains[support_dir];
    chain.requested = false;
    --chain.runs_left;
    ++chain.runs;
  }
  const EnvSweepResult result = SweepContainerEnvFilesIfLeaseFree(support_dir);
  {
    base::AutoLock lock(chains.lock);
    EnvSweepChain& chain = chains.chains[support_dir];
    if (chain.runs_left <= 0 ||
        (result == EnvSweepResult::kDone && !chain.requested)) {
      chain.pending = false;
      return;
    }
  }
  PostContainerEnvSweep(std::move(support_dir));
}

void PostContainerEnvSweep(base::FilePath support_dir) {
  base::ThreadPool::PostDelayedTask(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::BEST_EFFORT,
       base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&SweepAndMaybeRetry, std::move(support_dir)),
      kEnvSweepRetryDelay);
}

}  // namespace

bool SweepStaleContainerEnvFiles(const base::FilePath& support_dir) {
  const base::ScopedFD run = OpenCheckedRunDirectory(support_dir);
  if (!run.is_valid()) {
    // Nothing here can be removed safely, now or on a retry.
    return true;
  }
  return RemoveStaleContainerEnvFiles(run.get(), support_dir.Append("run"));
}

EnvSweepResult SweepContainerEnvFilesIfLeaseFree(
    const base::FilePath& support_dir) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  {
    const base::ScopedFD run = OpenCheckedRunDirectory(support_dir);
    if (!run.is_valid()) {
      return EnvSweepResult::kDone;
    }
    // Names only, to decide whether the lease is worth taking.
    base::FileEnumerator entries(support_dir.Append("run"),
                                 /*recursive=*/false,
                                 base::FileEnumerator::DIRECTORIES,
                                 base::StrCat({kContainerEnvDirPrefix, "*"}));
    if (entries.Next().empty()) {
      return EnvSweepResult::kDone;
    }
  }
  // Closing `lease` on return releases it.
  base::ScopedFD lease;
  switch (TakeRuntimeLifecycleLease(support_dir, &lease)) {
    case RunLockResult::kTaken:
      // No live process is inside a create while this one holds the lease,
      // so every entry is a leftover: all go, whatever their age.
      return SweepStaleContainerEnvFiles(support_dir)
                 ? EnvSweepResult::kDone
                 : EnvSweepResult::kRetryLater;
    case RunLockResult::kHeldElsewhere:
      // Each entry may be the env-file of that process's create in flight.
      return EnvSweepResult::kRetryLater;
    case RunLockResult::kRefused:
      // No mutation can take the lease either, so none can write a new
      // file; what is there cannot be removed safely.
      return EnvSweepResult::kDone;
  }
  NOTREACHED();
}

void ScheduleContainerEnvSweep(const base::FilePath& support_dir) {
  {
    EnvSweepChains& chains = Chains();
    base::AutoLock lock(chains.lock);
    EnvSweepChain& chain = chains.chains[support_dir];
    chain.requested = true;
    chain.runs_left = kEnvSweepRetries;
    if (chain.pending) {
      return;
    }
    chain.pending = true;
  }
  PostContainerEnvSweep(support_dir);
}

int ContainerEnvSweepRunsForTesting(const base::FilePath& support_dir) {
  EnvSweepChains& chains = Chains();
  base::AutoLock lock(chains.lock);
  const auto chain = chains.chains.find(support_dir);
  return chain == chains.chains.end() ? 0 : chain->second.runs;
}

void SweepStaleContainerEnvFilesAtStartup(const base::FilePath& support_dir) {
  if (SweepContainerEnvFilesIfLeaseFree(support_dir) ==
      EnvSweepResult::kRetryLater) {
    ScheduleContainerEnvSweep(support_dir);
  }
}

ToolResult SystemContainerCreateHost::RunAdminScript(
    const std::string& script) {
  ToolOptions options;
  options.new_process_group = true;
  return RunToolWith(base::FilePath(kOsascript), {"-e", script},
                     kAdminScriptTimeout, options);
}

void SystemContainerCreateHost::Pause(base::TimeDelta delay) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  base::PlatformThread::Sleep(delay);
}

ContainerResult EnsureAppleSystemStarted(ContainerCli& cli,
                                         CreateProgress progress) {
  const std::vector<std::string> status = {"system", "status"};
  if (cli.Run(status, kInspectTimeout).success()) {
    return base::ok();
  }
  progress(0.8, "Starting Apple Container system service...");
  if (ContainerResult started =
          RunOrFail(cli, {"system", "start", "--enable-kernel-install"},
                    kRuntimeStartTimeout);
      !started.has_value()) {
    return started;
  }
  if (cli.Run(status, kInspectTimeout).success()) {
    progress(0.95, "Apple Container system service is running");
    return base::ok();
  }
  return base::unexpected(std::string(
      "Apple Container CLI is installed, but `container system status` is not "
      "healthy after `container system start`."));
}

ContainerResult EnsureAppleHostDns(ContainerCli& cli,
                                   ContainerCreateHost& host,
                                   CreateProgress progress) {
  base::expected<bool, std::string> configured = HostDnsConfigured(cli);
  if (!configured.has_value()) {
    return base::unexpected(std::move(configured.error()));
  }
  if (*configured) {
    return base::ok();
  }
  progress(0.97, "Authorizing Apple Container access to host services...");
  if (ContainerResult created = RunWithAdmin(
          [&host](const std::string& script) {
            return host.RunAdminScript(script);
          },
          host.ContainerProgram(), "Apple Container CLI",
          base::StrCat({" system dns create ", kAppleContainerHost,
                        " --localhost ", kAppleHostForwardingAddress}),
          kAppleDnsDescription);
      !created.has_value()) {
    return created;
  }
  configured = HostDnsConfigured(cli);
  if (!configured.has_value()) {
    return base::unexpected(std::move(configured.error()));
  }
  if (!*configured) {
    return base::unexpected(
        base::StrCat({"Apple Container did not retain the required `",
                      kAppleContainerHost, "` localhost domain"}));
  }
  return base::ok();
}

ContainerCreateStage::ContainerCreateStage(
    ContainerTool tool,
    ContainerCreateConfig config,
    std::vector<std::string> keyring_args,
    std::unique_ptr<ContainerEnvFile> env_file)
    : tool_(tool),
      config_(std::move(config)),
      keyring_args_(std::move(keyring_args)),
      env_file_(std::move(env_file)) {}

ContainerCreateStage::~ContainerCreateStage() = default;

bool ContainerCreateStage::has_env_file() const {
  return !!env_file_;
}

ContainerResult ContainerCreateStage::Run(ContainerCli& cli) {
  // Once: the env-file is gone after the first run.
  CHECK(!ran_);
  CHECK(cli.tool() == tool_);
  ran_ = true;
  const std::vector<std::string> args =
      ContainerRunArgs(tool_, config_, keyring_args_,
                       env_file_ ? env_file_->path() : base::FilePath());
  const ToolResult result = cli.Run(args, kContainerCreateTimeout);
  // The CLI has read the file, or never will: it goes now, on every path.
  env_file_.reset();
  if (!result.success()) {
    // The child read the keys: nothing it printed is passed on (X1 r2 I1).
    return base::unexpected(KeyedContainerFailure("Container create", result,
                                                  kContainerCreateTimeout));
  }
  return base::ok();
}

base::expected<std::unique_ptr<ContainerCreateStage>, std::string>
StageContainerCreate(ContainerCli& cli,
                     ContainerCreateHost& host,
                     const ContainerCreateConfig& config,
                     const ContainerApiKeys& keys) {
  // What an earlier browser left goes first, whether or not this create
  // writes a file (self r1 I1). The caller holds the lease.
  host.RemoveStaleEnvFiles();
  // A value the env-file cannot carry stops the create before the
  // administrator prompt, the keyring or anything else (self r1 I2).
  const base::expected<std::string, std::string> contents =
      keys.EnvFileContents();
  if (!contents.has_value()) {
    return base::unexpected(contents.error());
  }
  const ContainerTool tool = cli.tool();
  if (tool == ContainerTool::kAppleContainer) {
    if (ContainerResult started = EnsureAppleSystemStarted(cli, &NoProgress);
        !started.has_value()) {
      return base::unexpected(std::move(started.error()));
    }
    if (ContainerResult dns = EnsureAppleHostDns(cli, host, &NoProgress);
        !dns.has_value()) {
      return base::unexpected(std::move(dns.error()));
    }
  }
  if (base::expected<void, std::string> seeded =
          host.SeedRuntimeRoot(config.data_dir);
      !seeded.has_value()) {
    return base::unexpected(std::move(seeded.error()));
  }
  // With an existing container, this also checks its custody and mounts
  // (commands.rs:1881). Its launch args are the ones `run` uses: Tauri's
  // rt.start runs the provisioner again after the removal (docker.rs:212),
  // which only repeats this run's work for the same folders, so a replace
  // does not, and has one step fewer that can fail after the old container
  // is gone (X1 r2 I2).
  base::expected<std::vector<std::string>, std::string> keyring =
      host.PrepareKeyring(tool, config);
  if (!keyring.has_value()) {
    return base::unexpected(std::move(keyring.error()));
  }
  // Written, checked (ContainerEnvFile::Create) and synced last, so the
  // file lives only from here to the end of `run`.
  std::unique_ptr<ContainerEnvFile> env_file;
  if (!keys.empty()) {
    base::expected<std::unique_ptr<ContainerEnvFile>, std::string> written =
        host.WriteEnvFile(*contents);
    if (!written.has_value()) {
      return base::unexpected(std::move(written.error()));
    }
    env_file = std::move(*written);
  }
  return std::make_unique<ContainerCreateStage>(
      tool, config, std::move(*keyring), std::move(env_file));
}

ContainerResult CreateContainer(ContainerCli& cli,
                                ContainerCreateHost& host,
                                const ContainerCreateConfig& config,
                                const ContainerApiKeys& keys) {
  base::expected<std::unique_ptr<ContainerCreateStage>, std::string> stage =
      StageContainerCreate(cli, host, config, keys);
  if (!stage.has_value()) {
    return base::unexpected(std::move(stage.error()));
  }
  return (*stage)->Run(cli);
}

ContainerResult RemoveContainerForReplace(ContainerCli& cli,
                                          std::string_view name,
                                          ContainerStatus status) {
  if (status == ContainerStatus::kRunning ||
      status == ContainerStatus::kRestarting) {
    const ToolResult stopped =
        cli.Run(StopArgs(name), kContainerCommandTimeout);
    if (!stopped.success()) {
      return base::unexpected(KeyedContainerFailure(
          "Stopping the old container", stopped, kContainerCommandTimeout));
    }
  }
  if (status != ContainerStatus::kNotFound) {
    const ToolResult removed =
        cli.Run({"rm", std::string(name)}, kContainerCommandTimeout);
    if (!removed.success()) {
      return base::unexpected(KeyedContainerFailure(
          "Removing the old container", removed, kContainerCommandTimeout));
    }
  }
  return base::ok();
}

ContainerStartResult RecreateContainer(ContainerCli& cli,
                                       ContainerCreateHost& host,
                                       PortOps& ports,
                                       const RuntimeConfig& config,
                                       const ContainerCreateConfig& create,
                                       const ContainerApiKeys& keys) {
  ContainerStartResult recreate;
  // A port the probe cannot check (C1, 3 Dec 00:05) would fail the
  // pre-flight after the rm: it is refused before anything is staged,
  // stopped or removed, so the old container stays. No settle: it may
  // hold the ports.
  if (const std::optional<uint16_t> unknown =
          ports.FirstUnknown(ContainerPublishes(config))) {
    recreate.result = base::unexpected(CantCheckPortError(*unknown));
    return recreate;
  }
  // Everything the create needs, the env-file written and checked included,
  // is ready while the old container is still intact (commands.rs:1881;
  // self r1 I2, X1 r2 I2). Tauri's keys cannot fail here; the browser's
  // checks and its env-file can, and must not cost the user a working
  // container. `stage` removes the env-file on every return.
  base::expected<std::unique_ptr<ContainerCreateStage>, std::string> stage =
      StageContainerCreate(cli, host, create, keys);
  if (!stage.has_value()) {
    recreate.result = base::unexpected(std::move(stage.error()));
    return recreate;
  }
  const base::expected<ContainerStatus, std::string> status =
      InspectContainer(cli, create.name);
  if (!status.has_value()) {
    recreate.result = base::unexpected(status.error());
    return recreate;
  }
  // A missing container is never created shared on the network outside
  // setup's LAN gate (C2 swap r1 I-2).
  if (*status == ContainerStatus::kNotFound && config.expose_lan) {
    recreate.result =
        base::unexpected(std::string(kSharedContainerMissingError));
    return recreate;
  }
  if (ContainerResult removed =
          RemoveContainerForReplace(cli, create.name, *status);
      !removed.has_value()) {
    recreate.result = std::move(removed);
    return recreate;
  }
  return RunStagedCreateAfterRemoval(cli, host, ports, config,
                                     std::move(stage));
}

ContainerStartResult RunStagedCreateAfterRemoval(
    ContainerCli& cli,
    ContainerCreateHost& host,
    PortOps& ports,
    const RuntimeConfig& config,
    std::unique_ptr<ContainerCreateStage> stage) {
  host.Pause(kAfterRemovePause);
  ContainerStartResult start = PreflightPorts(cli, config, ports);
  // A refusal, or the managed container running again by now (which only
  // another create under this lease could do): no `run`.
  if (!start.result.has_value() || start.already_running) {
    return start;
  }
  start.result = (*stage)->Run(cli);
  return start;
}

ContainerStartResult RecreateContainerReadingKeys(
    ContainerCli& cli,
    ContainerCreateHost& host,
    PortOps& ports,
    const RuntimeConfig& config,
    const ContainerCreateConfig& create,
    base::FunctionRef<base::expected<ContainerApiKeys, std::string>()>
        read_keys) {
  ContainerStartResult refused;
  // RecreateContainer's check, before the keys are read (X3 x3fix-eacces
  // r1 m1). RecreateContainer runs it again right before its stage, as
  // always: the read takes time.
  if (const std::optional<uint16_t> unknown =
          ports.FirstUnknown(ContainerPublishes(config))) {
    refused.result = base::unexpected(CantCheckPortError(*unknown));
    return refused;
  }
  base::expected<ContainerApiKeys, std::string> keys = read_keys();
  if (!keys.has_value()) {
    refused.result = base::unexpected(std::move(keys.error()));
    return refused;
  }
  return RecreateContainer(cli, host, ports, config, create, *keys);
}

base::FilePath ManagedContainerDataDir(const RuntimeConfig& config,
                                       const base::FilePath& home) {
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  return RuntimeRootDir(
      [&env](std::string_view key) {
        // GetVar takes a cstring_view, which needs a NUL-terminated string.
        return env->GetVar(std::string(key));
      },
      config, home, SupportDirectory(home));
}

ContainerResult CreateManagedContainer(ContainerCli& cli,
                                       const base::FilePath& program,
                                       const RuntimeConfig& config,
                                       const base::FilePath& home,
                                       const ManagedContainerKeys& keys) {
  SystemContainerCreateHost host(program, InstallPrefix(home),
                                 SupportDirectory(home));
  return CreateContainer(
      cli, host,
      ContainerCreateConfigFor(config, ManagedContainerDataDir(config, home)),
      ContainerCreateKeyAccess::Open(keys));
}

base::expected<std::unique_ptr<ContainerCreateStage>, std::string>
StageManagedContainerCreate(ContainerCli& cli,
                            const base::FilePath& program,
                            const RuntimeConfig& config,
                            const base::FilePath& home,
                            const ManagedContainerKeys& keys) {
  // The stage holds no reference to the host, so it may outlive it.
  SystemContainerCreateHost host(program, InstallPrefix(home),
                                 SupportDirectory(home));
  return StageContainerCreate(
      cli, host,
      ContainerCreateConfigFor(config, ManagedContainerDataDir(config, home)),
      ContainerCreateKeyAccess::Open(keys));
}

ContainerStartResult RecreateManagedContainer(ContainerCli& cli,
                                              const base::FilePath& program,
                                              const RuntimeConfig& config,
                                              const base::FilePath& home) {
  SystemContainerCreateHost host(program, InstallPrefix(home),
                                 SupportDirectory(home));
  SystemPortOps ports;
  return RecreateContainerReadingKeys(
      cli, host, ports, config,
      ContainerCreateConfigFor(config, ManagedContainerDataDir(config, home)),
      [&home] { return ContainerCreateKeyAccess::ReadManaged(home); });
}

// The image update's managed entry points (container_update.h) live here,
// as RecreateManagedContainer does: they read the keys with the one reader
// :core has (ContainerCreateKeyAccess).
ContainerUpdateProgress StartManagedContainerUpdate(
    ContainerCli& cli,
    const base::FilePath& program,
    const RuntimeConfig& config,
    const base::FilePath& home,
    const ContainerRecord& previous) {
  SystemContainerCreateHost host(program, InstallPrefix(home),
                                 SupportDirectory(home));
  SystemPortOps ports;
  const ContainerCreateConfig create =
      ContainerCreateConfigFor(config, ManagedContainerDataDir(config, home));
  ContainerUpdateProgress progress = StartContainerUpdate(
      cli, host, ports, config, create, previous,
      [&home] { return ContainerCreateKeyAccess::ReadManaged(home); });
  // What the recovery, and the service's health wait, need of the steps
  // that are not finished.
  progress.state.config = config;
  progress.state.home = home;
  return progress;
}

ContainerUpdateProgress RecoverManagedContainerUpdate(
    ContainerUpdateProgress replaced,
    std::string health_error) {
  // Copies, before the state is moved below.
  const RuntimeConfig config = replaced.state.config;
  const base::FilePath home = replaced.state.home;
  const ContainerTool tool = DetectContainerTool();
  const base::FilePath program = ResolveToolProgram(tool);
  SystemContainerCli cli(tool, program);
  SystemContainerCreateHost host(program, InstallPrefix(home),
                                 SupportDirectory(home));
  const ContainerCreateConfig create =
      ContainerCreateConfigFor(config, ManagedContainerDataDir(config, home));
  return RecoverContainerUpdate(
      cli, host, create, std::move(replaced.state), std::move(health_error),
      [&home] { return ContainerCreateKeyAccess::ReadManaged(home); });
}

base::expected<base::FilePath, std::string> InstallContainerRuntime(
    ContainerTool tool,
    HostTools& tools,
    const base::FilePath& support_dir,
    CreateProgress progress) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::FilePath brew = FindBrewPath(tools);
  ToolOptions group;
  group.new_process_group = true;
  if (tool == ContainerTool::kDocker) {
    // docker.rs:80-160.
    progress(0.1, "Installing Docker runtime...");
    if (brew.empty()) {
      return base::unexpected(std::string(kHomebrewRequired));
    }
    progress(0.3, "Installing Colima and Docker CLI via Homebrew...");
    const ToolResult installed = RunToolWith(
        brew, {"install", "colima", "docker"}, kFormulaInstallTimeout, group);
    if (!installed.success()) {
      return base::unexpected(base::StrCat(
          {"Failed to install Colima/Docker via Homebrew: ",
           installed.timed_out ? "timed out" : FirstLine(installed.err)}));
    }
    progress(0.7, "Starting Colima VM...");
    const base::FilePath colima = ColimaProgram(tools);
    const ToolResult started =
        RunToolWith(colima, {"start", "--cpu", "2", "--memory", "4"},
                    kRuntimeStartTimeout, group);
    if (!started.success()) {
      std::string_view detail = FirstLine(started.err);
      if (!started.launched) {
        detail = "colima could not be started";
      } else if (started.timed_out) {
        detail = "timed out";
      }
      return base::unexpected(
          base::StrCat({"Failed to start Colima: ", detail}));
    }
    progress(1.0, "Docker runtime installed");
    return ResolveToolProgram(tool);
  }

  // apple.rs:169-228.
  progress(0.0, "Preparing to install Apple container CLI...");
  {
    SystemContainerCli probe(tool, ResolveToolProgram(tool));
    if (!probe.Run({"--version"}, kInspectTimeout).success()) {
      if (brew.empty()) {
        return base::unexpected(std::string(kHomebrewRequired));
      }
      progress(0.4, "Installing Apple Container CLI via Homebrew...");
      const ToolResult installed = RunToolWith(brew, {"install", "container"},
                                               kFormulaInstallTimeout, group);
      if (!installed.success()) {
        return base::unexpected(base::StrCat(
            {"Failed to install Apple Container CLI: ",
             installed.timed_out ? "timed out" : FirstLine(installed.err),
             ". Try the signed installer package from "
             "https://github.com/apple/container/releases"}));
      }
    }
  }
  const base::FilePath program = ResolveToolProgram(tool);
  SystemContainerCli cli(tool, program);
  if (ContainerResult started = EnsureAppleSystemStarted(cli, progress);
      !started.has_value()) {
    return base::unexpected(std::move(started.error()));
  }
  SystemContainerCreateHost host(program, base::FilePath(), support_dir);
  if (ContainerResult dns = EnsureAppleHostDns(cli, host, progress);
      !dns.has_value()) {
    return base::unexpected(std::move(dns.error()));
  }
  progress(1.0, "Apple Container CLI installed and system service running");
  return program;
}

ContainerResult PullContainerImage(ContainerCli& cli,
                                   std::string_view image,
                                   CreateProgress progress) {
  progress(0.0, base::StrCat({"Pulling image ", image, "..."}));
  std::vector<std::string> args = {"pull", std::string(image)};
  if (cli.tool() == ContainerTool::kAppleContainer) {
    if (ContainerResult started = EnsureAppleSystemStarted(cli, &NoProgress);
        !started.has_value()) {
      return started;
    }
    args = {"image", "pull", std::string(image)};
  }
  if (ContainerResult pulled = RunOrFail(cli, args, kImagePullTimeout);
      !pulled.has_value()) {
    return pulled;
  }
  progress(1.0, "Image pull complete");
  return base::ok();
}

}  // namespace magican::runtime
