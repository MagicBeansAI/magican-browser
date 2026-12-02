// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_UNINSTALL_RUNNER_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_UNINSTALL_RUNNER_H_

#include <sys/types.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/runtime/container_runtime.h"
#include "chrome/browser/magican/runtime/host_prerequisites.h"
#include "chrome/browser/magican/runtime/launch_agent_mac.h"
#include "chrome/browser/magican/runtime/tool_runner.h"
#include "chrome/browser/magican/runtime/uninstall_plan.h"

// Running uninstall (P2-02 slice 5): Tauri's run_cleanup (cleanup.rs:99-537)
// step for step over uninstall_plan.h's plan and deletion rules.
namespace magican::runtime {

// Where uninstall works, resolved as Tauri resolves it.
struct UninstallContext {
  UninstallContext();
  UninstallContext(const UninstallContext&);
  UninstallContext& operator=(const UninstallContext&);
  ~UninstallContext();

  // manifest_path() (manifest.rs:64-67).
  base::FilePath manifest;
  // install_prefix() (native_runtime.rs:71-77).
  base::FilePath install_prefix;
  // macos_service_path() (native_runtime.rs:1547-1555).
  base::FilePath service_plist;
  // The legacy autostart agent (cleanup.rs:374-376).
  base::FilePath legacy_plist;
  // desktop_quit_marker_path() (config.rs:926-928).
  base::FilePath quit_marker;
  UninstallRoots roots;
  uid_t uid = 0;
};

// The browser's context: HomeDirectory(), its support dir, MAGICIAN_PREFIX,
// MAGICIAN_DESKTOP_QUIT_MARKER and geteuid(), with the browser's own bundle
// never deleted. Blocking.
UninstallContext SystemUninstallContext();

// What uninstall runs besides deleting files. Blocking.
class UninstallHost {
 public:
  virtual ~UninstallHost() = default;
  // AppState's container runtime (main.rs:860-890): the CLI when Tauri
  // would hold one, else null.
  virtual ContainerCli* ContainerRuntime() = 0;
  // The docker or container CLI, as ResolveToolProgram finds it; empty when
  // it is not installed.
  virtual base::FilePath ToolProgram(ContainerTool tool) = 0;
  // Runs `program` with `args` as the leader of a new process group, killed
  // with its group after `timeout`. An empty `program` is not launched.
  virtual ToolResult Run(const base::FilePath& program,
                         const std::vector<std::string>& args,
                         base::TimeDelta timeout) = 0;
  virtual LaunchctlRunner& Launchctl() = 0;
  // Finds Homebrew and colima.
  virtual HostTools& Tools() = 0;
  // `osascript -e <script>`, as Run runs a child.
  virtual ToolResult RunAdminScript(const std::string& script) = 0;
};

// The real host: every child through tool_runner in its own process group.
class SystemUninstallHost : public UninstallHost {
 public:
  // `container_tool` is the runtime Tauri would hold (HasContainerRuntime),
  // else nullopt.
  explicit SystemUninstallHost(std::optional<ContainerTool> container_tool);
  SystemUninstallHost(const SystemUninstallHost&) = delete;
  SystemUninstallHost& operator=(const SystemUninstallHost&) = delete;
  ~SystemUninstallHost() override;

  ContainerCli* ContainerRuntime() override;
  base::FilePath ToolProgram(ContainerTool tool) override;
  ToolResult Run(const base::FilePath& program,
                 const std::vector<std::string>& args,
                 base::TimeDelta timeout) override;
  LaunchctlRunner& Launchctl() override;
  HostTools& Tools() override;
  ToolResult RunAdminScript(const std::string& script) override;

 private:
  std::unique_ptr<ContainerCli> container_;
  std::unique_ptr<LaunchctlRunner> launchctl_;
  SystemHostTools tools_;
};

// The whole run's error when a data folder it would remove is a symlink on
// a runtime root's route (DeletionRefusal::kLinkOnRuntimeRoute; C1, 2 Dec
// 15:30). Fixed text, no path.
inline constexpr char kLinkedDataFolderRefused[] =
    "Uninstall refused: a recorded data folder is a symbolic link on the "
    "path to a runtime folder. Nothing was removed.";

// run_cleanup (cleanup.rs:99-190) for `mode`: the manifest read, the plan,
// then every step in order. No step stops the ones after it, as in Tauri;
// each failure is reported as a summary line with only the first line of
// its cause. The value is the summary, one line each, joined by "\n". The
// error is Tauri's (no manifest, or an unknown mode), or
// kLinkedDataFolderRefused: a plan that removes data folders is checked
// before its first step, and one recorded folder that is a link on a
// runtime root's route fails the run with nothing stopped or deleted.
// Blocking.
base::expected<std::string, std::string> RunUninstall(
    std::string_view mode,
    const UninstallContext& context,
    UninstallHost& host);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_UNINSTALL_RUNNER_H_
