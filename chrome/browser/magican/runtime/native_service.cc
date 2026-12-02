// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/native_service.h"

#include <sys/stat.h>

#include <algorithm>
#include <array>

#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/native_package.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"

namespace magican::runtime {
namespace {

constexpr char kConfigFlag[] = "--magician-config";
constexpr char kDesktopAppFlag[] = "--desktop-app";
constexpr char kDesktopLogFlag[] = "--desktop-log";
constexpr char kProgramArgumentsKey[] = "<key>ProgramArguments</key>";
constexpr char kArrayOpen[] = "<array>";
constexpr char kArrayClose[] = "</array>";
constexpr char kStringOpen[] = "<string>";
constexpr char kStringClose[] = "</string>";
constexpr size_t kMaxSeedBytes = 8 * 1024 * 1024;
constexpr size_t kMaxPlistBytes = 1024 * 1024;
constexpr char kUnknownError[] = "unknown operating-system error";

// The files container::seed_runtime_config_if_missing writes, by their
// path under the data folder (container/mod.rs:73-108,156-196).
constexpr std::array<std::string_view, 6> kConfigSeeds = {
    "magician-config.yaml",
    "llm-router.yaml",
    "scopes/anonymous/default/goals/goal_01JD000000HARNESSRE1100000.md",
    "scopes/anonymous/default/agent_runtime/agents/harness-sre/"
    "definition.agent.yaml",
    "scopes/anonymous/default/agent_runtime/agents/cto/definition.agent.yaml",
    "scopes/anonymous/default/agent_runtime/agents/internal-system-analyst/"
    "definition.agent.yaml",
};

// seed_runtime_root's copies (native_runtime.rs:766-770): never
// `.env.development`, whose empty `KEY=` lines would shadow `.env`.
constexpr std::array<std::pair<std::string_view, std::string_view>, 3>
    kCopiedSeeds = {{
        {"decision-engine.yaml", "decision-engine.yaml"},
        {".env.example", ".env"},
        {"operator-config.template.yaml", "operator-config.yaml"},
    }};

bool IsRegularFile(const base::FilePath& path) {
  struct stat info = {};
  return stat(path.value().c_str(), &info) == 0 && S_ISREG(info.st_mode);
}

// `args.windows(2).find(|pair| pair[0] == flag).map(|pair| pair[1])`.
std::optional<std::string> FlagValue(const std::vector<std::string>& args,
                                     std::string_view flag) {
  for (size_t i = 0; i + 1 < args.size(); ++i) {
    if (args[i] == flag) {
      return args[i + 1];
    }
  }
  return std::nullopt;
}

// seed_runtime_file_if_missing (container/mod.rs:198-227), with the
// contents read from `source`.
base::expected<void, std::string> SeedIfMissing(const base::FilePath& source,
                                                const base::FilePath& dest) {
  if (base::PathExists(dest)) {
    return base::ok();
  }
  std::string contents;
  if (!IsRegularFile(source) ||
      !base::ReadFileToStringWithMaxSize(source, &contents, kMaxSeedBytes)) {
    // Not in this package: Tauri writes its own copy here.
    return base::ok();
  }
  const base::FilePath parent = dest.DirName();
  if (!base::CreateDirectory(parent)) {
    return base::unexpected(
        base::StrCat({"Failed to create ", parent.value()}));
  }
  base::File file(dest, base::File::FLAG_CREATE | base::File::FLAG_WRITE);
  if (!file.IsValid()) {
    if (file.error_details() == base::File::FILE_ERROR_EXISTS) {
      return base::ok();
    }
    return base::unexpected(base::StrCat({"Failed to create ", dest.value()}));
  }
  if (!file.WriteAtCurrentPosAndCheck(base::as_byte_span(contents))) {
    return base::unexpected(base::StrCat({"Failed to seed ", dest.value()}));
  }
  return base::ok();
}

std::string LaunchctlFailure(std::string_view purpose,
                             const LaunchctlResult& result) {
  return CommandFailure(purpose, result);
}

// register_and_start_service (native_runtime.rs:788-832).
base::expected<void, std::string> RegisterAndStartService(
    NativeServiceTools& tools,
    const base::FilePath& prefix,
    const base::FilePath& runtime_root,
    const base::FilePath& home,
    uid_t uid) {
  const base::FilePath plist = LaunchAgentPlistPath(home);
  if (plist.empty()) {
    return base::unexpected(
        "Could not locate the home directory for LaunchAgents");
  }
  if (!base::CreateDirectory(plist.DirName())) {
    return base::unexpected(
        base::StrCat({"Could not create ", plist.DirName().value()}));
  }
  // Re-registering keeps what the existing registration records.
  const std::vector<std::string> candidate =
      BrowserSupervisorArgs(runtime_root);
  std::vector<std::string> args = candidate;
  std::string existing;
  if (base::ReadFileToStringWithMaxSize(plist, &existing, kMaxPlistBytes)) {
    if (std::optional<std::vector<std::string>> recorded =
            RecordedFallbackArgs(existing, prefix, runtime_root)) {
      args = MergeSupervisorArgs(
          *recorded, candidate,
          [](const base::FilePath& bundle) {
            return base::DirectoryExists(bundle);
          },
          [&home](const base::FilePath& bundle) {
            return IsApplicationsBundle(bundle, home);
          });
    }
  }
  const std::string body =
      RenderMacosService(prefix, runtime_root, args,
                         ServicePathEnv(prefix, home, tools.host().PathEnv()));
  if (!base::WriteFile(plist, body)) {
    return base::unexpected(base::StrCat({"Could not write ", plist.value()}));
  }
  LaunchctlRunner& launchctl = tools.launchctl();
  launchctl.Run(BootoutArgs(uid));
  const LaunchctlResult enabled = launchctl.Run(EnableArgs(uid));
  if (!enabled.success) {
    return base::unexpected(
        LaunchctlFailure("enable the Magician backend LaunchAgent", enabled));
  }
  const LaunchctlResult registered = launchctl.Run(BootstrapArgs(uid, plist));
  if (!registered.success) {
    return base::unexpected(LaunchctlFailure(
        "register the Magician backend LaunchAgent", registered));
  }
  const LaunchctlResult started =
      launchctl.Run(KickstartArgs(uid, /*kill_running=*/true));
  if (!started.success) {
    return base::unexpected(
        LaunchctlFailure("start the Magician backend LaunchAgent", started));
  }
  return base::ok();
}

}  // namespace

std::vector<std::string> BrowserSupervisorArgs(
    const base::FilePath& runtime_root) {
  return {kConfigFlag, runtime_root.Append("magician-config.yaml").value()};
}

std::vector<std::pair<std::string, std::vector<std::string>>> SplitFlags(
    const std::vector<std::string>& args) {
  std::vector<std::pair<std::string, std::vector<std::string>>> items;
  size_t index = 0;
  while (index < args.size()) {
    const std::string& token = args[index];
    const std::string flag = token.substr(0, token.find('='));
    const bool paired =
        token.starts_with("--") && token.find('=') == std::string::npos &&
        index + 1 < args.size() && !args[index + 1].starts_with("--");
    if (paired) {
      items.emplace_back(flag,
                         std::vector<std::string>{token, args[index + 1]});
      index += 2;
    } else {
      items.emplace_back(flag, std::vector<std::string>{token});
      index += 1;
    }
  }
  return items;
}

std::vector<std::string> MergeSupervisorArgs(
    const std::vector<std::string>& recorded,
    const std::vector<std::string>& candidate,
    base::FunctionRef<bool(const base::FilePath&)> bundle_exists,
    base::FunctionRef<bool(const base::FilePath&)> preferred) {
  std::optional<std::string> config = FlagValue(candidate, kConfigFlag);
  if (!config) {
    config = FlagValue(recorded, kConfigFlag);
  }
  const std::optional<std::string> recorded_bundle =
      FlagValue(recorded, kDesktopAppFlag);
  const std::optional<std::string> candidate_bundle =
      FlagValue(candidate, kDesktopAppFlag);
  const bool candidate_wins =
      candidate_bundle &&
      (preferred(base::FilePath(*candidate_bundle)) || !recorded_bundle ||
       !bundle_exists(base::FilePath(*recorded_bundle)));
  const std::optional<std::string>& bundle =
      candidate_wins ? candidate_bundle : recorded_bundle;
  const std::optional<std::string> log =
      FlagValue(candidate_wins ? candidate : recorded, kDesktopLogFlag);
  std::vector<std::string> merged;
  if (config) {
    merged.insert(merged.end(), {kConfigFlag, *config});
  }
  if (bundle) {
    merged.insert(merged.end(), {kDesktopAppFlag, *bundle});
    if (log) {
      merged.insert(merged.end(), {kDesktopLogFlag, *log});
    }
  }
  for (const auto& [flag, tokens] : SplitFlags(recorded)) {
    if (flag != kConfigFlag && flag != kDesktopAppFlag &&
        flag != kDesktopLogFlag) {
      merged.insert(merged.end(), tokens.begin(), tokens.end());
    }
  }
  return merged;
}

bool IsApplicationsBundle(const base::FilePath& bundle,
                          const base::FilePath& home) {
  return PathStartsWith(bundle, base::FilePath("/Applications")) ||
         (!home.empty() && PathStartsWith(bundle, home.Append("Applications")));
}

std::string XmlEscape(std::string_view value) {
  std::string out;
  for (const char c : value) {
    switch (c) {
      case '&':
        out += "&amp;";
        break;
      case '<':
        out += "&lt;";
        break;
      case '>':
        out += "&gt;";
        break;
      case '"':
        out += "&quot;";
        break;
      case '\'':
        out += "&apos;";
        break;
      default:
        out.push_back(c);
    }
  }
  return out;
}

std::string XmlUnescape(std::string_view value) {
  std::string out(value);
  for (const auto& [from, to] :
       std::array<std::pair<std::string_view, std::string_view>, 5>{{
           {"&lt;", "<"},
           {"&gt;", ">"},
           {"&quot;", "\""},
           {"&apos;", "'"},
           {"&amp;", "&"},
       }}) {
    base::ReplaceSubstringsAfterOffset(&out, 0, from, to);
  }
  return out;
}

std::optional<PlistProgramArguments> ParsePlistProgramArguments(
    std::string_view plist) {
  const size_t key = plist.find(kProgramArgumentsKey);
  if (key == std::string_view::npos) {
    return std::nullopt;
  }
  const std::string_view after_key =
      plist.substr(key + std::string_view(kProgramArgumentsKey).size());
  const size_t array_start = after_key.find(kArrayOpen);
  const size_t array_end = after_key.find(kArrayClose);
  if (array_start == std::string_view::npos ||
      array_end == std::string_view::npos || array_end < array_start) {
    return std::nullopt;
  }
  const std::string_view array = after_key.substr(
      array_start,
      array_end + std::string_view(kArrayClose).size() - array_start);
  PlistProgramArguments parsed;
  parsed.array = std::string(array);
  std::vector<std::string_view> pieces = base::SplitStringPieceUsingSubstr(
      array, kStringOpen, base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL);
  for (size_t i = 1; i < pieces.size(); ++i) {
    const size_t close = pieces[i].find(kStringClose);
    if (close != std::string_view::npos) {
      parsed.items.push_back(XmlUnescape(pieces[i].substr(0, close)));
    }
  }
  return parsed;
}

std::optional<std::vector<std::string>> RecordedFallbackArgs(
    std::string_view existing,
    const base::FilePath& prefix,
    const base::FilePath& runtime_root) {
  const std::string bound_root =
      base::StrCat({"<key>MAGICIAN_ROOT_DIR</key><string>",
                    XmlEscape(runtime_root.value()), "</string>"});
  std::optional<PlistProgramArguments> parsed =
      ParsePlistProgramArguments(existing);
  if (!parsed) {
    return std::nullopt;
  }
  const std::string binary = prefix.Append("magic-supervisor.bin").value();
  if (existing.find(bound_root) == std::string_view::npos ||
      parsed->items.empty() || parsed->items.front() != binary) {
    return std::nullopt;
  }
  return std::vector<std::string>(parsed->items.begin() + 1,
                                  parsed->items.end());
}

std::string ServicePathEnv(const base::FilePath& prefix,
                           const base::FilePath& home,
                           const std::optional<std::string>& path_env) {
  std::vector<std::string> paths;
  auto push = [&paths](std::string_view path) {
    if (!path.empty() && path.find('\n') == std::string_view::npos &&
        path.find('\r') == std::string_view::npos &&
        !std::ranges::contains(paths, path)) {
      paths.emplace_back(path);
    }
  };
  push(prefix.value());
  if (!home.empty()) {
    push(home.Append(".local").Append("bin").value());
    push(home.Append(".cargo").Append("bin").value());
  }
  push("/opt/homebrew/bin");
  push("/usr/local/bin");
  if (path_env) {
    for (std::string_view path : base::SplitStringPiece(
             *path_env, ":", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL)) {
      push(path);
    }
  }
  for (std::string_view path : {"/usr/bin", "/bin", "/usr/sbin", "/sbin"}) {
    push(path);
  }
  // join_paths fails on an entry with the separator; Tauri then keeps PATH.
  if (std::ranges::any_of(paths, [](const std::string& path) {
        return path.find(':') != std::string::npos;
      })) {
    return path_env.value_or(std::string());
  }
  return base::JoinString(paths, ":");
}

std::string RenderMacosService(const base::FilePath& prefix,
                               const base::FilePath& runtime_root,
                               const std::vector<std::string>& supervisor_args,
                               std::string_view service_path) {
  std::string program_arguments = base::StrCat(
      {kStringOpen, XmlEscape(prefix.Append("magic-supervisor.bin").value()),
       kStringClose});
  for (const std::string& arg : supervisor_args) {
    base::StrAppend(&program_arguments,
                    {kStringOpen, XmlEscape(arg), kStringClose});
  }
  const std::string working = XmlEscape(prefix.value());
  const std::string runtime = XmlEscape(runtime_root.value());
  const std::string path = XmlEscape(service_path);
  const std::string log = XmlEscape(
      runtime_root.Append("logs").Append("native-supervisor.log").value());
  return base::StrCat({
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
      "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
      "<plist version=\"1.0\"><dict>\n"
      "  <key>Label</key><string>",
      kLaunchAgentLabel,
      "</string>\n"
      "  <key>ProgramArguments</key><array>",
      program_arguments,
      "</array>\n"
      "  <key>WorkingDirectory</key><string>",
      working,
      "</string>\n"
      "  <key>EnvironmentVariables</key><dict>\n"
      "    <key>MAGICIAN_ROOT_DIR</key><string>",
      runtime,
      "</string>\n"
      "    <key>MAGICIAN_HOST_GATEWAY_URL</key>"
      "<string>http://127.0.0.1:3017</string>\n"
      "    <key>PATH</key><string>",
      path,
      "</string>\n"
      "  </dict>\n"
      "  <key>RunAtLoad</key><true/>\n"
      "  <key>KeepAlive</key><true/>\n"
      "  <key>ProcessType</key><string>Background</string>\n"
      "  <key>StandardOutPath</key><string>",
      log,
      "</string>\n"
      "  <key>StandardErrorPath</key><string>",
      log,
      "</string>\n"
      "</dict></plist>\n",
  });
}

base::expected<void, std::string> SeedRuntimeRoot(
    const base::FilePath& prefix,
    const base::FilePath& runtime_root) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (!base::CreateDirectory(runtime_root)) {
    return base::unexpected(
        base::StrCat({"Could not create ", runtime_root.value()}));
  }
  const base::FilePath seed = prefix.Append("share").Append("seed");
  for (std::string_view relative : kConfigSeeds) {
    if (auto seeded =
            SeedIfMissing(seed.Append(relative), runtime_root.Append(relative));
        !seeded.has_value()) {
      return seeded;
    }
  }
  for (const auto& [source_name, destination_name] : kCopiedSeeds) {
    const base::FilePath source = seed.Append(source_name);
    const base::FilePath destination = runtime_root.Append(destination_name);
    if (IsRegularFile(source) && !base::PathExists(destination) &&
        !base::CopyFile(source, destination)) {
      return base::unexpected(base::StrCat(
          {"Could not seed ", destination.value(), " from ", source.value()}));
    }
  }
  if (!base::CreateDirectory(runtime_root.Append("logs"))) {
    return base::unexpected("Could not create native runtime logs");
  }
  return base::ok();
}

base::expected<void, std::string> SeedContainerRuntimeConfig(
    const base::FilePath& prefix,
    const base::FilePath& runtime_root) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  // docker.rs:203-210, apple.rs:268-275.
  if (!base::CreateDirectory(runtime_root)) {
    return base::unexpected(
        base::StrCat({"Failed to create runtime root ", runtime_root.value()}));
  }
  const base::FilePath seed = prefix.Append("share").Append("seed");
  for (std::string_view relative : kConfigSeeds) {
    if (auto seeded =
            SeedIfMissing(seed.Append(relative), runtime_root.Append(relative));
        !seeded.has_value()) {
      return seeded;
    }
  }
  return base::ok();
}

bool ScriptSupports(const base::FilePath& script, std::string_view feature) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  std::string text;
  return base::ReadFileToStringWithMaxSize(script, &text, kMaxSeedBytes) &&
         text.find(feature) != std::string::npos;
}

std::string SupervisorArgsJson(const std::vector<std::string>& args) {
  base::ListValue list;
  for (const std::string& arg : args) {
    list.Append(arg);
  }
  return base::WriteJson(list).value_or("[]");
}

base::expected<void, std::string> PrepareRuntimeAndStart(
    NativeServiceTools& tools,
    const base::FilePath& prefix,
    const base::FilePath& runtime_root,
    const base::FilePath& home,
    uid_t uid) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  base::expected<PackageManifest, std::string> manifest =
      ReadPackageManifest(prefix);
  if (!manifest.has_value()) {
    return base::unexpected(std::move(manifest.error()));
  }
  if (auto valid = ValidateInstalledDir(prefix, *manifest);
      !valid.has_value()) {
    return valid;
  }
  if (auto seeded = SeedRuntimeRoot(prefix, runtime_root);
      !seeded.has_value()) {
    return seeded;
  }
  const base::FilePath script =
      prefix.Append("scripts").Append("native-runtime-service.py");
  if (tools.host().IsFile(script)) {
    constexpr std::string_view kPurpose =
        "register and start the native backend with the reviewed data "
        "folder";
    std::vector<std::string> args = {script.value(), "start",
                                     "--prefix",     prefix.value(),
                                     "--data-dir",   runtime_root.value()};
    // An older package's script does not know the flag.
    if (ScriptSupports(script, "--supervisor-args-json")) {
      args.push_back("--supervisor-args-json");
      args.push_back(SupervisorArgsJson(BrowserSupervisorArgs(runtime_root)));
    }
    const base::FilePath python = FindProgramOnPath(tools.host(), "python3");
    const ToolResult result = python.empty()
                                  ? ToolResult()
                                  : tools.RunScript(python, std::move(args));
    if (result.success()) {
      return base::ok();
    }
    std::string_view detail = FirstErrorLine(result);
    if (!result.launched) {
      detail = "python3 could not be started";
    } else if (result.timed_out) {
      detail = "timed out after 10 minutes";
    } else if (detail.empty()) {
      detail = kUnknownError;
    }
    return base::unexpected(
        base::StrCat({"Could not ", kPurpose, ": ", detail}));
  }
  const base::FilePath plist = LaunchAgentPlistPath(home);
  if (!plist.empty() && tools.host().IsFile(plist)) {
    return EnsureServiceStarted(tools.launchctl(), uid, plist);
  }
  return RegisterAndStartService(tools, prefix, runtime_root, home, uid);
}

}  // namespace magican::runtime
