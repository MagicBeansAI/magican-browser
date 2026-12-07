// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_CREATE_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_CREATE_H_

#include <stdint.h>

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/runtime/container_runtime.h"
#include "chrome/browser/magican/runtime/host_prerequisites.h"
#include "chrome/browser/magican/runtime/port_check.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/runtime/tool_runner.h"

// Creating and recreating the managed container (P2-02 slice 4b): Tauri's
// rt.start (container/docker.rs:203-295, container/apple.rs:265-328),
// recreate_container_inner (commands.rs:1871-1928), and the runtime install
// and image pull of execute_setup (setup.rs:1007-1082).
//
// The API keys of magician.toml's [api_keys] (container_api_keys.h, C1's
// 2 Dec 07:20 decision) reach the CLI only in a 0600 env-file passed with
// --env-file and removed as soon as `run` returns, on every path. Tauri put
// them on argv as `-e NAME=VALUE`; here no value is ever on argv, in a log
// or in an error text.
//
// This is :core's public header for the create, and it names no key: the
// functions that take the keys themselves are in container_create_internal.h,
// which :runtime cannot include (self r1 I3, container_api_keys.h).
namespace magican::runtime {

// ContainerConfig::from_desktop_config (container/mod.rs:111-154) without
// its env_vars: the plain ones are ContainerPlainEnv, the keys the env-file.
struct ContainerCreateConfig {
  ContainerCreateConfig();
  ContainerCreateConfig(const ContainerCreateConfig&);
  ContainerCreateConfig(ContainerCreateConfig&&);
  ContainerCreateConfig& operator=(const ContainerCreateConfig&);
  ContainerCreateConfig& operator=(ContainerCreateConfig&&);
  ~ContainerCreateConfig();

  std::string image;
  std::string name;
  // runtime_root_dir(), bind-mounted at /data by the keyring's launch args.
  base::FilePath data_dir;
  std::string update_label;
  uint16_t magician_port = 3002;
  uint16_t magicutor_port = 3003;
  // network.expose_lan: Magician's port on every interface
  // (ContainerPublishes).
  bool expose_lan = false;
  double cpu_cores = 2.0;
  uint32_t memory_gb = 4;
  bool host_gateway_enabled = true;
};

ContainerCreateConfig ContainerCreateConfigFor(const RuntimeConfig& config,
                                               const base::FilePath& data_dir);

// publish_spec (docker.rs:727-733): the `-p` value of one of
// ContainerPublishes (port_check.h), "127.0.0.1:" first for kLoopback.
std::string PublishSpec(const ContainerPublish& publish);

// format!("{}", cpus) for --cpus: "2" for 2.0, "1.5" for 1.5.
std::string CpuLimitText(double cpus);

// The `-e NAME=VALUE` pairs Tauri passes that carry no secret, in a fixed
// order (Tauri iterates a HashMap): MAGICIAN_ROOT_DIR=/data and, with the
// gateway on, MAGICIAN_HOST_GATEWAY_URL (container/mod.rs:126-150);
// MAGICIAN_CONTAINER_HOST (runtime_env_for_container, :61-71); and
// MAGICUTOR_TRUST_GATEWAY=1 (docker.rs:273-278, apple.rs:308-311).
std::vector<std::pair<std::string, std::string>> ContainerPlainEnv(
    ContainerTool tool,
    const ContainerCreateConfig& config);

// rt.start's argv after the program, for macOS (no `--network host`):
//   docker:    run -d --name N --restart unless-stopped
//   container: run -d --name N
// then the keyring's launch args, -p for each port, --cpus, --memory, the
// plain -e pairs, `--env-file <env_file>` unless `env_file` is empty, and
// the image. No API key value is a parameter, so none can be on argv.
std::vector<std::string> ContainerRunArgs(
    ContainerTool tool,
    const ContainerCreateConfig& config,
    const std::vector<std::string>& keyring_args,
    const base::FilePath& env_file);

// dns_domain_list_contains (apple.rs:419-421).
bool DnsDomainListContains(std::string_view output, std::string_view expected);

// The AppleScript run_with_admin builds (container/mod.rs:349-363), with
// `\` and `"` escaped in both strings.
std::string AdminShellScript(std::string_view command,
                             std::string_view description);

// run_with_admin (container/mod.rs:349-380) for `<program><arguments>`:
// `run_script` runs `osascript -e` with AdminShellScript's text. Tauri pastes
// the program path into the root shell unquoted, so a path that is not
// absolute or holds anything but [A-Za-z0-9/._+-] is refused before any
// prompt, naming `program_label`. `arguments` must be fixed text that starts
// with a space. A cancelled prompt and other failures give Tauri's texts,
// with only the first stderr line (P2-02 slices 4b and 5).
ContainerResult RunWithAdmin(
    base::FunctionRef<ToolResult(const std::string& script)> run_script,
    const base::FilePath& program,
    std::string_view program_label,
    std::string_view arguments,
    std::string_view description);

// colima_program (docker.rs:474-485): the Apple Silicon or Intel Homebrew
// path when it is a file, else the first `colima` on an absolute PATH entry.
base::FilePath ColimaProgram(HostTools& tools);

// run_with_admin's description and Apple Container's host alias
// (apple.rs:13,141-147, container/mod.rs:58).
inline constexpr char kAppleContainerHost[] = "host.container.internal";
inline constexpr char kAppleHostForwardingAddress[] = "203.0.113.113";
inline constexpr char kAppleDnsDescription[] =
    "configure Apple Container access to Magican host services";

// container_env_file.h belongs to the private :container_api_keys, so this
// public header only names the class (self r2 n4).
class ContainerEnvFile;

// A create made ready before anything changes (X1 r2 I2): Apple Container's
// system and DNS, the seed, the keyring's launch args, and the env-file
// written, checked and synced when a key is set. A replace stages before it
// stops or removes the old container, so a failure up to here, the env-file
// included, destroys nothing. Destroying the stage removes the env-file, so
// it is gone on every path, whether `run` happened or not.
class ContainerCreateStage {
 public:
  ContainerCreateStage(ContainerTool tool,
                       ContainerCreateConfig config,
                       std::vector<std::string> keyring_args,
                       std::unique_ptr<ContainerEnvFile> env_file);
  ContainerCreateStage(const ContainerCreateStage&) = delete;
  ContainerCreateStage& operator=(const ContainerCreateStage&) = delete;
  ~ContainerCreateStage();

  bool has_env_file() const;

  // rt.start's `run` (ContainerRunArgs) with the staged args and env-file,
  // through `cli`, which must be of the staged tool. Once only. The env-file
  // is removed right after `run`, whether it succeeded, failed or timed
  // out. A failure is KeyedContainerFailure's fixed text. Blocking.
  ContainerResult Run(ContainerCli& cli);

 private:
  const ContainerTool tool_;
  const ContainerCreateConfig config_;
  const std::vector<std::string> keyring_args_;
  std::unique_ptr<ContainerEnvFile> env_file_;
  bool ran_ = false;
};

// What the create needs besides the CLI. Blocking.
class ContainerCreateHost {
 public:
  virtual ~ContainerCreateHost() = default;
  // The CLI program the create runs: the keyring's --engine and the
  // administrator DNS command.
  virtual base::FilePath ContainerProgram() = 0;
  // seed_runtime_config_if_missing, data folder included.
  virtual base::expected<void, std::string> SeedRuntimeRoot(
      const base::FilePath& data_dir) = 0;
  // keyring::prepare: the launch args.
  virtual base::expected<std::vector<std::string>, std::string> PrepareKeyring(
      ContainerTool tool,
      const ContainerCreateConfig& config) = 0;
  // Removes the env-files an earlier browser left, as
  // SweepStaleContainerEnvFiles does, and arranges a retry when one cannot
  // go. Every create runs it first, keys or not.
  virtual void RemoveStaleEnvFiles() = 0;
  // The env-file holding `contents`, which arranges a retry if a removal
  // fails, the cleanup of its own failed write included (X3 I3).
  virtual base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
  WriteEnvFile(std::string_view contents) = 0;
  // `osascript -e <script>`.
  virtual ToolResult RunAdminScript(const std::string& script) = 0;
  // tokio::time::sleep.
  virtual void Pause(base::TimeDelta delay) = 0;
};

// The real host: SeedContainerRuntimeConfig from the installed prefix,
// PrepareContainerKeyring, SweepStaleContainerEnvFiles and the env-file
// under <support>/run.
class SystemContainerCreateHost : public ContainerCreateHost {
 public:
  SystemContainerCreateHost(base::FilePath program,
                            base::FilePath prefix,
                            base::FilePath support_dir);
  ~SystemContainerCreateHost() override;

  base::FilePath ContainerProgram() override;
  base::expected<void, std::string> SeedRuntimeRoot(
      const base::FilePath& data_dir) override;
  base::expected<std::vector<std::string>, std::string> PrepareKeyring(
      ContainerTool tool,
      const ContainerCreateConfig& config) override;
  void RemoveStaleEnvFiles() override;
  base::expected<std::unique_ptr<ContainerEnvFile>, std::string> WriteEnvFile(
      std::string_view contents) override;
  ToolResult RunAdminScript(const std::string& script) override;
  void Pause(base::TimeDelta delay) override;

 private:
  const base::FilePath program_;
  const base::FilePath prefix_;
  const base::FilePath support_dir_;
};

// Who owns an env-file (X1 r2 I3). Every create holds the runtime-lifecycle
// lease from before its env-file is written until after it is removed
// (RunMutation takes the lease; StageContainerCreate writes the file; the
// stage removes it before the mutation ends). So:
//  - While a process holds the lease, no live process is inside a create,
//    and every container-env.* entry is a leftover of a process that quit,
//    crashed or was killed, or whose own removal failed. The lease holder
//    owns all of them and removes all of them, whatever their age.
//  - While another process holds the lease, each entry may belong to that
//    process's create in flight, which can last kContainerCreateTimeout and
//    more, so no age makes one safe to remove without the lease. None is
//    touched; the sweep is retried under the lease later.
// A dead browser's CLI may still be running without the lease. Apple
// Container's `container run` reads --env-file only after it has fetched and
// unpacked the image (containerConfigFromFlags, then Parser.process), so
// removing the file under it fails that orphaned create closed: no key
// leaks and nothing is created. That is the price of never leaving a key
// file behind a quick restart.

// Removes every container-env.* directory, and the env file in each, under
// <support>/run (self r1 I1), whatever its age: only for a caller that holds
// the lease (see above). <support>/run must pass OpenCheckedRunDirectory's
// checks; then only entries with that prefix directly under it are touched,
// each opened without following a symlink and skipped unless it is this
// user's (RemoveStaleContainerEnvFiles). The service runs it each time it
// takes the lease, for any mutation, and every create runs it again. False
// when an unlink of this user's entry failed (the caller schedules
// ScheduleContainerEnvSweep). Blocking.
bool SweepStaleContainerEnvFiles(const base::FilePath& support_dir);

enum class EnvSweepResult {
  // Nothing of this user's is left, or nothing can be removed safely: the
  // run folder or the lease failed its checks, so no mutation can write a
  // new file either.
  kDone,
  // Another process holds the lease, or an unlink failed.
  kRetryLater,
};

// The sweep for a caller without the lease, whoever the owner marker names:
// only this browser ever writes container-env.*, and a leftover holds API
// keys, so removing it is safe whichever app manages the runtime. Nothing
// happens unless <support>/run passes its checks and holds a container-env.*
// entry, so a browser that never created one does not create the lease
// file. Otherwise it takes the lease without waiting and, when it gets it,
// sweeps everything (SweepStaleContainerEnvFiles) and releases it. When
// another process holds it, nothing is touched. Blocking.
EnvSweepResult SweepContainerEnvFilesIfLeaseFree(
    const base::FilePath& support_dir);

// SweepContainerEnvFilesIfLeaseFree on the thread pool kEnvSweepRetryDelay
// from now, and again after each kRetryLater, kEnvSweepRetries runs at most.
// For an env-file whose removal failed, a leftover a mutation's sweep could
// not remove, and a startup sweep that found the lease held (X1 r2 I3).
// One chain per support dir at most (self x1r2 m3): a request while one is
// pending posts nothing, resets its count to kEnvSweepRetries runs and keeps
// it going past its next run. Needs the thread pool. Any thread.
void ScheduleContainerEnvSweep(const base::FilePath& support_dir);
inline constexpr base::TimeDelta kEnvSweepRetryDelay = base::Minutes(1);
inline constexpr int kEnvSweepRetries = 120;

// Once at browser start (self r1 I1), from the host relay's thread
// (host_relay_service.cc): SweepContainerEnvFilesIfLeaseFree, so a leftover
// of a browser that crashed during a create goes now, however young (X1 r2
// I3), and ScheduleContainerEnvSweep when it answers kRetryLater. Blocking.
void SweepStaleContainerEnvFilesAtStartup(const base::FilePath& support_dir);

// Limits. Tauri waits on every one of these without a limit. `run` may pull
// the image first, as `docker run` and `container run` do when it is
// missing; the env-file lives until it returns.
inline constexpr base::TimeDelta kContainerCreateTimeout = base::Minutes(30);
inline constexpr base::TimeDelta kImagePullTimeout = base::Minutes(30);
inline constexpr base::TimeDelta kRuntimeStartTimeout = base::Minutes(10);
inline constexpr base::TimeDelta kAdminScriptTimeout = base::Minutes(10);

// The old managed container's stop, when it is running or restarting, then
// its removal, unless it is missing: the half of a replace (setup's) or a
// recreate (restart_with_new_config's) that destroys it. A failure is
// KeyedContainerFailure's. Blocking.
ContainerResult RemoveContainerForReplace(ContainerCli& cli,
                                          std::string_view name,
                                          ContainerStatus status);

// What RecreateContainer does after RemoveContainerForReplace succeeded
// (container_create_internal.h), and the image update's replace after its
// own removal (container_update.h): kAfterRemovePause, then the port
// pre-flight (PreflightPorts), then the stage's `run`. A refusal, or the
// managed container running again by then (which only another create under
// this lease could do): no `run`. The caller holds the lease. `stage` is
// destroyed on return, so its env-file is gone on every path. Blocking.
ContainerStartResult RunStagedCreateAfterRemoval(
    ContainerCli& cli,
    ContainerCreateHost& host,
    PortOps& ports,
    const RuntimeConfig& config,
    std::unique_ptr<ContainerCreateStage> stage);

// The progress hook of a step: Tauri's ProgressCallback(fraction, message).
using CreateProgress = base::FunctionRef<void(double, std::string_view)>;

// ensure_system_started (apple.rs:77-100).
ContainerResult EnsureAppleSystemStarted(ContainerCli& cli,
                                         CreateProgress progress);

// ensure_host_service_dns (apple.rs:120-155): when `container system dns
// list --quiet` lacks host.container.internal, create it with the
// administrator prompt, then check again. The program path goes into the
// administrator shell command, so one with anything but [A-Za-z0-9/._+-]
// is refused (Tauri pastes it in as is).
ContainerResult EnsureAppleHostDns(ContainerCli& cli,
                                   ContainerCreateHost& host,
                                   CreateProgress progress);

class ContainerApiKeys;
class ContainerCreateKeyAccess;

// magician.toml's [api_keys] for one managed create, read and already
// checked for the env-file. A step that removes the old container before
// the create (setup's replace) reads this first, so a refusal leaves the
// old container as it was (self r1 I2). Opaque: no member reaches a value,
// and only container_create.cc opens it (ContainerCreateKeyAccess).
class ManagedContainerKeys {
 public:
  ManagedContainerKeys(ManagedContainerKeys&&);
  ManagedContainerKeys& operator=(ManagedContainerKeys&&);
  ManagedContainerKeys(const ManagedContainerKeys&) = delete;
  ManagedContainerKeys& operator=(const ManagedContainerKeys&) = delete;
  ~ManagedContainerKeys();

 private:
  friend class ContainerCreateKeyAccess;

  explicit ManagedContainerKeys(std::unique_ptr<ContainerApiKeys> keys);

  std::unique_ptr<ContainerApiKeys> keys_;
};

// The keys from magician.toml at ConfigPathForHome(home), read under
// settings::ConfigFileLock(), with the env-file's checks (a line break, NUL,
// not UTF-8, too long) applied. The error names no value. Blocking.
base::expected<ManagedContainerKeys, std::string> ReadManagedContainerKeys(
    const base::FilePath& home);

// setup's create, staged with `keys`, the system host and runtime_root_dir()
// for `config` (StageContainerCreate, container_create_internal.h) before
// its replace stops or removes anything (X1 r2 I2). Blocking.
base::expected<std::unique_ptr<ContainerCreateStage>, std::string>
StageManagedContainerCreate(ContainerCli& cli,
                            const base::FilePath& program,
                            const RuntimeConfig& config,
                            const base::FilePath& home,
                            const ManagedContainerKeys& keys);

// The browser's create for start_container: CreateContainer
// (container_create_internal.h) with `keys`, the system host and
// runtime_root_dir() for `config`. Blocking.
ContainerResult CreateManagedContainer(ContainerCli& cli,
                                       const base::FilePath& program,
                                       const RuntimeConfig& config,
                                       const base::FilePath& home,
                                       const ManagedContainerKeys& keys);

// The browser's recreate for restart_with_new_config and recreate_loopback
// (RecreateContainerReadingKeys): a port the probe cannot check refused
// first, then the keys read and checked as ReadManagedContainerKeys does,
// then RecreateContainer's steps, which change nothing before the whole
// create is staged, the env-file written and checked included (X1 r2 I2).
// Blocking.
ContainerStartResult RecreateManagedContainer(ContainerCli& cli,
                                              const base::FilePath& program,
                                              const RuntimeConfig& config,
                                              const base::FilePath& home);

// The managed container's data folder: runtime_root_dir() for `config`.
base::FilePath ManagedContainerDataDir(const RuntimeConfig& config,
                                       const base::FilePath& home);

// ContainerRuntime::install on macOS (docker.rs:80-160, apple.rs:169-228),
// once the host prerequisites are in. Homebrew must already be there: the
// browser does not bootstrap it (slice 3 deviation 1). The value is the CLI
// program, resolved again after the install. Blocking.
base::expected<base::FilePath, std::string> InstallContainerRuntime(
    ContainerTool tool,
    HostTools& tools,
    const base::FilePath& support_dir,
    CreateProgress progress);

// pull_image (docker.rs:162-178, apple.rs:230-247).
ContainerResult PullContainerImage(ContainerCli& cli,
                                   std::string_view image,
                                   CreateProgress progress);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_CREATE_H_
