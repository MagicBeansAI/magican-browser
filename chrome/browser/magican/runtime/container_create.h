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
#include "chrome/browser/magican/runtime/container_api_keys.h"
#include "chrome/browser/magican/runtime/container_env_file.h"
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
  uint16_t magician_port = 3002;
  uint16_t magicutor_port = 3003;
  double cpu_cores = 2.0;
  uint32_t memory_gb = 4;
  bool host_gateway_enabled = true;
};

ContainerCreateConfig ContainerCreateConfigFor(const RuntimeConfig& config,
                                               const base::FilePath& data_dir);

// publish_spec (docker.rs:727-733): Magicutor's port on host loopback only.
std::string PublishSpec(uint16_t host, uint16_t container);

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

// run_with_admin's description and Apple Container's host alias
// (apple.rs:13,141-147, container/mod.rs:58).
inline constexpr char kAppleContainerHost[] = "host.container.internal";
inline constexpr char kAppleHostForwardingAddress[] = "203.0.113.113";
inline constexpr char kAppleDnsDescription[] =
    "configure Apple Container access to Magican host services";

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
  // The env-file holding `contents`.
  virtual base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
  WriteEnvFile(std::string_view contents) = 0;
  // `osascript -e <script>`.
  virtual ToolResult RunAdminScript(const std::string& script) = 0;
  // tokio::time::sleep.
  virtual void Pause(base::TimeDelta delay) = 0;
};

// The real host: SeedContainerRuntimeConfig from the installed prefix,
// PrepareContainerKeyring, and the env-file under <support>/run after the
// stale ones there are removed.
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
  base::expected<std::unique_ptr<ContainerEnvFile>, std::string> WriteEnvFile(
      std::string_view contents) override;
  ToolResult RunAdminScript(const std::string& script) override;
  void Pause(base::TimeDelta delay) override;

 private:
  const base::FilePath program_;
  const base::FilePath prefix_;
  const base::FilePath support_dir_;
};

// Limits. Tauri waits on every one of these without a limit. `run` may pull
// the image first, as `docker run` and `container run` do when it is
// missing; the env-file lives until it returns.
inline constexpr base::TimeDelta kContainerCreateTimeout = base::Minutes(30);
inline constexpr base::TimeDelta kImagePullTimeout = base::Minutes(30);
inline constexpr base::TimeDelta kRuntimeStartTimeout = base::Minutes(10);
inline constexpr base::TimeDelta kAdminScriptTimeout = base::Minutes(10);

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

// rt.start: Apple Container's system and DNS first, then the data folder
// and seed, the keyring, the env-file when a key is set, and `run`. The
// env-file is removed right after `run`, whether it succeeded, failed or
// timed out. A failure is ToolCommandFailure's text with every key value
// redacted.
ContainerResult CreateContainer(ContainerCli& cli,
                                ContainerCreateHost& host,
                                const ContainerCreateConfig& config,
                                const ContainerApiKeys& keys);

// recreate_container_inner after the runtime check: the keyring checked
// before anything changes, stop if running, remove if present, 500 ms, the
// port pre-flight, then CreateContainer. Tauri frees every port holder
// after the stop, the app's or not (:1897-1916); this uses
// PreflightContainerPorts, which frees only the app's own and reports a
// foreign holder with the port check for `port-conflict` (D6).
ContainerStartResult RecreateContainer(ContainerCli& cli,
                                       ContainerCreateHost& host,
                                       PortOps& ports,
                                       const RuntimeConfig& config,
                                       const ContainerCreateConfig& create,
                                       const ContainerApiKeys& keys);

// The keys from magician.toml at ConfigPathForHome(home), read under
// settings::ConfigFileLock(). Blocking.
base::expected<ContainerApiKeys, std::string> ReadManagedContainerApiKeys(
    const base::FilePath& home);

// The browser's create for start_container and setup: the keys, then
// CreateContainer with the system host and runtime_root_dir() for `config`.
// Blocking.
ContainerResult CreateManagedContainer(ContainerCli& cli,
                                       const base::FilePath& program,
                                       const RuntimeConfig& config,
                                       const base::FilePath& home);

// The browser's recreate for restart_with_new_config. Blocking.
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
