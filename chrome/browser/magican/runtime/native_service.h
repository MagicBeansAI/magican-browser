// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_NATIVE_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_NATIVE_SERVICE_H_

#include <sys/types.h>

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/runtime/host_prerequisites.h"
#include "chrome/browser/magican/runtime/launch_agent_mac.h"
#include "chrome/browser/magican/runtime/tool_runner.h"

// Registering and starting the installed native backend
// (native_runtime.rs:365-401,756-832,885-1095,1628-1738).
namespace magican::runtime {

// supervisor_args (native_runtime.rs:1062-1080) as the browser records them:
// the runtime config only. D5: the browser never records itself as
// --desktop-app, so the supervisor keeps relaunching Tauri.
std::vector<std::string> BrowserSupervisorArgs(
    const base::FilePath& runtime_root);

// split_flags (native_runtime.rs:913-935).
std::vector<std::pair<std::string, std::vector<std::string>>> SplitFlags(
    const std::vector<std::string>& args);

// merge_supervisor_args (native_runtime.rs:944-998).
std::vector<std::string> MergeSupervisorArgs(
    const std::vector<std::string>& recorded,
    const std::vector<std::string>& candidate,
    base::FunctionRef<bool(const base::FilePath&)> bundle_exists,
    base::FunctionRef<bool(const base::FilePath&)> preferred);

// is_applications_bundle (native_runtime.rs:937-942).
bool IsApplicationsBundle(const base::FilePath& bundle,
                          const base::FilePath& home);

// xml_escape and xml_unescape (native_runtime.rs:1047-1055,1628-1635).
std::string XmlEscape(std::string_view value);
std::string XmlUnescape(std::string_view value);

// plist_program_arguments (native_runtime.rs:1029-1045): the
// <array>…</array> text and its <string> items.
struct PlistProgramArguments {
  std::string array;
  std::vector<std::string> items;
};
std::optional<PlistProgramArguments> ParsePlistProgramArguments(
    std::string_view plist);

// recorded_fallback_args (native_runtime.rs:1000-1016).
std::optional<std::vector<std::string>> RecordedFallbackArgs(
    std::string_view existing,
    const base::FilePath& prefix,
    const base::FilePath& runtime_root);

// service_path_env (native_runtime.rs:1637-1672) on macOS. `path_env` is the
// browser's PATH.
std::string ServicePathEnv(const base::FilePath& prefix,
                           const base::FilePath& home,
                           const std::optional<std::string>& path_env);

// render_macos_service (native_runtime.rs:1703-1738).
std::string RenderMacosService(const base::FilePath& prefix,
                               const base::FilePath& runtime_root,
                               const std::vector<std::string>& supervisor_args,
                               std::string_view service_path);

// seed_runtime_root (native_runtime.rs:756-786). Tauri seeds the runtime
// config, router tables, the reliability goal and three agent definitions
// from copies compiled into the app (container/mod.rs:73-108,156-196). The
// browser has none, so it seeds the same files from the package's
// share/seed, where package-release.sh puts them (:150-162), and skips any
// the package lacks. Blocking.
base::expected<void, std::string> SeedRuntimeRoot(
    const base::FilePath& prefix,
    const base::FilePath& runtime_root);

// seed_runtime_config_if_missing (container/mod.rs:156-196), which the
// managed container's create runs before keyring provisioning: create the
// data folder, then the six files Tauri compiles in, from the installed
// package's share/seed when one is there. The browser has no compiled copies,
// so a missing source is skipped, as SeedRuntimeRoot skips it; the image's
// entrypoint seeds the same files when they are missing
// (scripts/container-entrypoint.sh:20-80). Never .env and no logs folder:
// those are the native install's. Blocking.
base::expected<void, std::string> SeedContainerRuntimeConfig(
    const base::FilePath& prefix,
    const base::FilePath& runtime_root);

// script_supports (native_runtime.rs:906-911). Blocking.
bool ScriptSupports(const base::FilePath& script, std::string_view feature);

// supervisor_args_json (native_runtime.rs:1091-1095).
std::string SupervisorArgsJson(const std::vector<std::string>& args);

// Tauri waits on native-runtime-service.py without a limit.
inline constexpr base::TimeDelta kServiceScriptTimeout = base::Minutes(10);

// What prepare_runtime_and_start runs: a child for native-runtime-service.py,
// and launchctl.
class NativeServiceTools {
 public:
  virtual ~NativeServiceTools() = default;
  virtual ToolResult RunScript(const base::FilePath& python,
                               const std::vector<std::string>& args) = 0;
  virtual LaunchctlRunner& launchctl() = 0;
  virtual HostTools& host() = 0;
};

// prepare_runtime_and_start (native_runtime.rs:365-401) on macOS: check the
// installed prefix, seed the data folder, then let the package's
// native-runtime-service.py register and start the backend, or else start
// an existing registration, or else register_and_start_service
// (native_runtime.rs:788-832). `home` locates the LaunchAgent. Blocking.
base::expected<void, std::string> PrepareRuntimeAndStart(
    NativeServiceTools& tools,
    const base::FilePath& prefix,
    const base::FilePath& runtime_root,
    const base::FilePath& home,
    uid_t uid);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_NATIVE_SERVICE_H_
