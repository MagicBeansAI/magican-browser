// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/native_service.h"

#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/strings/strcat.h"
#include "build/build_config.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

using Args = std::vector<std::string>;

constexpr uid_t kUid = 501;

// Every launchctl call succeeds and is recorded.
class RecordingLaunchctl : public LaunchctlRunner {
 public:
  RecordingLaunchctl();
  ~RecordingLaunchctl() override;

  LaunchctlResult Run(const Args& args) override {
    calls.push_back(args);
    return {true, ""};
  }

  std::vector<Args> calls;
};

RecordingLaunchctl::RecordingLaunchctl() = default;
RecordingLaunchctl::~RecordingLaunchctl() = default;

// Real files, a fixed PATH, and no formula installs.
class TestHostTools : public HostTools {
 public:
  TestHostTools();
  ~TestHostTools() override;

  bool IsFile(const base::FilePath& path) override {
    return base::PathExists(path) && !base::DirectoryExists(path);
  }
  bool IsExecutable(const base::FilePath& path) override {
    return executables.contains(path.value());
  }
  std::optional<std::string> PathEnv() override { return "/usr/bin:/bin"; }
  ToolResult InstallFormula(const base::FilePath&, std::string_view) override {
    ADD_FAILURE() << "unexpected brew install";
    return ToolResult();
  }

  std::set<std::string> executables = {"/usr/bin/python3"};
};

TestHostTools::TestHostTools() = default;
TestHostTools::~TestHostTools() = default;

class TestServiceTools : public NativeServiceTools {
 public:
  TestServiceTools();
  ~TestServiceTools() override;

  ToolResult RunScript(const base::FilePath& python,
                       const Args& args) override {
    scripts.emplace_back(python.value(), args);
    ToolResult result;
    result.launched = true;
    result.exit_code = script_exit;
    result.err = script_exit ? "boom\nmore" : "";
    return result;
  }
  LaunchctlRunner& launchctl() override { return launchctl_runner; }
  HostTools& host() override { return host_tools; }

  RecordingLaunchctl launchctl_runner;
  TestHostTools host_tools;
  std::vector<std::pair<std::string, Args>> scripts;
  int script_exit = 0;
};

TestServiceTools::TestServiceTools() = default;
TestServiceTools::~TestServiceTools() = default;

bool Never(const base::FilePath&) {
  return false;
}
bool Always(const base::FilePath&) {
  return true;
}

TEST(MagicanNativeService, TheBrowserRecordsOnlyTheConfig) {
  EXPECT_EQ(BrowserSupervisorArgs(base::FilePath("/Users/a/N")),
            (Args{"--magician-config", "/Users/a/N/magician-config.yaml"}));
}

TEST(MagicanNativeService, SplitFlagsPairsValues) {
  const auto items =
      SplitFlags({"--a", "1", "--b=2", "--c", "--d", "x", "loose"});
  ASSERT_EQ(items.size(), 5u);
  EXPECT_EQ(items[0], (std::pair<std::string, Args>{"--a", {"--a", "1"}}));
  EXPECT_EQ(items[1], (std::pair<std::string, Args>{"--b", {"--b=2"}}));
  EXPECT_EQ(items[2], (std::pair<std::string, Args>{"--c", {"--c"}}));
  EXPECT_EQ(items[3], (std::pair<std::string, Args>{"--d", {"--d", "x"}}));
  EXPECT_EQ(items[4], (std::pair<std::string, Args>{"loose", {"loose"}}));
}

// D5: the browser's candidate has no --desktop-app, so the recorded Tauri
// bundle, its log and any other recorded flag are kept; the config path
// follows the candidate.
TEST(MagicanNativeService, MergeKeepsTheRecordedApp) {
  const Args recorded = {"--magician-config", "/old/magician-config.yaml",
                         "--desktop-app",     "/Applications/Magican.app",
                         "--desktop-log",     "/old/logs/desktop.log",
                         "--manage-desktop=0"};
  const Args candidate = BrowserSupervisorArgs(base::FilePath("/new"));
  EXPECT_EQ(MergeSupervisorArgs(recorded, candidate, Never, Always),
            (Args{"--magician-config", "/new/magician-config.yaml",
                  "--desktop-app", "/Applications/Magican.app", "--desktop-log",
                  "/old/logs/desktop.log", "--manage-desktop=0"}));
  // Tauri's own rule, for a candidate that has a bundle.
  const Args tauri = {"--magician-config", "/new/magician-config.yaml",
                      "--desktop-app",     "/tmp/Dev.app",
                      "--desktop-log",     "/new/logs/desktop.log"};
  EXPECT_EQ(MergeSupervisorArgs(recorded, tauri, Always, Never)[3],
            "/Applications/Magican.app");
  EXPECT_EQ(MergeSupervisorArgs(recorded, tauri, Never, Never)[3],
            "/tmp/Dev.app");
  EXPECT_TRUE(IsApplicationsBundle(base::FilePath("/Applications/X.app"),
                                   base::FilePath("/Users/a")));
  EXPECT_TRUE(IsApplicationsBundle(base::FilePath("/Users/a/Applications/X"),
                                   base::FilePath("/Users/a")));
  EXPECT_FALSE(IsApplicationsBundle(base::FilePath("/ApplicationsX/X.app"),
                                    base::FilePath("/Users/a")));
}

TEST(MagicanNativeService, RendersAndReadsBackThePlist) {
  const base::FilePath prefix("/Users/a/.magician");
  const base::FilePath root("/Users/a/Notes & <x>");
  const Args args = {"--magician-config", "/Users/a/Notes & <x>/c.yaml"};
  const std::string plist = RenderMacosService(prefix, root, args, "/bin");
  EXPECT_NE(plist.find("<key>Label</key><string>ai.magicbeans.magican.backend"
                       "</string>"),
            std::string::npos);
  EXPECT_NE(plist.find("<key>MAGICIAN_ROOT_DIR</key><string>/Users/a/Notes "
                       "&amp; &lt;x&gt;</string>"),
            std::string::npos);
  EXPECT_NE(plist.find("<key>StandardOutPath</key><string>/Users/a/Notes "
                       "&amp; &lt;x&gt;/logs/native-supervisor.log</string>"),
            std::string::npos);
  EXPECT_TRUE(
      plist.starts_with("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"));
  EXPECT_TRUE(plist.ends_with("</dict></plist>\n"));

  const std::optional<PlistProgramArguments> parsed =
      ParsePlistProgramArguments(plist);
  ASSERT_TRUE(parsed.has_value());
  EXPECT_EQ(parsed->items,
            (Args{"/Users/a/.magician/magic-supervisor.bin",
                  "--magician-config", "/Users/a/Notes & <x>/c.yaml"}));
  EXPECT_TRUE(parsed->array.starts_with("<array>"));
  EXPECT_TRUE(parsed->array.ends_with("</array>"));

  EXPECT_EQ(RecordedFallbackArgs(plist, prefix, root),
            (Args{"--magician-config", "/Users/a/Notes & <x>/c.yaml"}));
  // Another data folder or installation is not this registration.
  EXPECT_FALSE(RecordedFallbackArgs(plist, prefix, base::FilePath("/other")));
  EXPECT_FALSE(RecordedFallbackArgs(plist, base::FilePath("/other"), root));
  EXPECT_FALSE(ParsePlistProgramArguments("<key>Label</key>"));
}

TEST(MagicanNativeService, ServicePathKeepsOrderWithoutDuplicates) {
  EXPECT_EQ(ServicePathEnv(base::FilePath("/p"), base::FilePath("/Users/a"),
                           "/usr/local/bin::/x:/bin"),
            "/p:/Users/a/.local/bin:/Users/a/.cargo/bin:/opt/homebrew/bin:"
            "/usr/local/bin:/x:/bin:/usr/bin:/usr/sbin:/sbin");
  EXPECT_EQ(
      ServicePathEnv(base::FilePath("/p"), base::FilePath(), std::nullopt),
      "/p:/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:"
      "/sbin");
  EXPECT_EQ(SupervisorArgsJson({"--a", "b\"c"}), "[\"--a\",\"b\\\"c\"]");
}

TEST(MagicanNativeService, SeedsMissingFilesOnly) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath prefix = dir.GetPath().AppendASCII("prefix");
  const base::FilePath seed = prefix.AppendASCII("share/seed");
  const base::FilePath root = dir.GetPath().AppendASCII("Notes");
  ASSERT_TRUE(base::CreateDirectory(
      seed.AppendASCII("scopes/anonymous/default/agent_runtime/agents/cto")));
  ASSERT_TRUE(base::WriteFile(seed.AppendASCII("magician-config.yaml"), "c"));
  ASSERT_TRUE(base::WriteFile(
      seed.AppendASCII("scopes/anonymous/default/agent_runtime/agents/cto/"
                       "definition.agent.yaml"),
      "cto"));
  ASSERT_TRUE(base::WriteFile(seed.AppendASCII(".env.example"), "KEY=\n"));
  ASSERT_TRUE(base::WriteFile(seed.AppendASCII("decision-engine.yaml"), "d"));
  ASSERT_TRUE(base::CreateDirectory(root));
  ASSERT_TRUE(base::WriteFile(root.AppendASCII("decision-engine.yaml"), "own"));

  ASSERT_TRUE(SeedRuntimeRoot(prefix, root).has_value());
  std::string text;
  ASSERT_TRUE(
      base::ReadFileToString(root.AppendASCII("magician-config.yaml"), &text));
  EXPECT_EQ(text, "c");
  ASSERT_TRUE(base::ReadFileToString(
      root.AppendASCII("scopes/anonymous/default/agent_runtime/agents/cto/"
                       "definition.agent.yaml"),
      &text));
  EXPECT_EQ(text, "cto");
  ASSERT_TRUE(
      base::ReadFileToString(root.AppendASCII("decision-engine.yaml"), &text));
  EXPECT_EQ(text, "own");
  EXPECT_TRUE(base::PathExists(root.AppendASCII(".env")));
  EXPECT_FALSE(base::PathExists(root.AppendASCII("llm-router.yaml")));
  EXPECT_FALSE(base::PathExists(root.AppendASCII("operator-config.yaml")));
  EXPECT_TRUE(base::DirectoryExists(root.AppendASCII("logs")));

  // A second run changes nothing it already wrote.
  ASSERT_TRUE(base::WriteFile(seed.AppendASCII("magician-config.yaml"), "new"));
  ASSERT_TRUE(SeedRuntimeRoot(prefix, root).has_value());
  ASSERT_TRUE(
      base::ReadFileToString(root.AppendASCII("magician-config.yaml"), &text));
  EXPECT_EQ(text, "c");
}

// P2-02 slice 4b: the container's seed is the six config files only.
TEST(MagicanNativeService, SeedsTheContainerConfigOnly) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath prefix = dir.GetPath().AppendASCII("prefix");
  const base::FilePath seed = prefix.AppendASCII("share/seed");
  const base::FilePath root = dir.GetPath().AppendASCII("Notes");
  ASSERT_TRUE(base::CreateDirectory(seed));
  ASSERT_TRUE(base::WriteFile(seed.AppendASCII("magician-config.yaml"), "c"));
  ASSERT_TRUE(base::WriteFile(seed.AppendASCII("llm-router.yaml"), "r"));
  ASSERT_TRUE(base::WriteFile(seed.AppendASCII(".env.example"), "KEY=\n"));
  ASSERT_TRUE(base::WriteFile(seed.AppendASCII("decision-engine.yaml"), "d"));

  ASSERT_TRUE(SeedContainerRuntimeConfig(prefix, root).has_value());
  std::string text;
  ASSERT_TRUE(
      base::ReadFileToString(root.AppendASCII("magician-config.yaml"), &text));
  EXPECT_EQ(text, "c");
  ASSERT_TRUE(
      base::ReadFileToString(root.AppendASCII("llm-router.yaml"), &text));
  EXPECT_EQ(text, "r");
  EXPECT_FALSE(base::PathExists(root.AppendASCII(".env")));
  EXPECT_FALSE(base::PathExists(root.AppendASCII("decision-engine.yaml")));
  EXPECT_FALSE(base::PathExists(root.AppendASCII("logs")));

  // No package: only the data folder is made.
  const base::FilePath bare = dir.GetPath().AppendASCII("Bare");
  ASSERT_TRUE(
      SeedContainerRuntimeConfig(dir.GetPath().AppendASCII("none"), bare)
          .has_value());
  EXPECT_TRUE(base::DirectoryExists(bare));
  EXPECT_TRUE(base::IsDirectoryEmpty(bare));
}

#if defined(ARCH_CPU_ARM64)
// An installed prefix that validate_installed_dir accepts.
base::FilePath MakeInstalledPrefix(const base::FilePath& dir) {
  const base::FilePath prefix = dir.AppendASCII("prefix");
  CHECK(base::CreateDirectory(prefix.AppendASCII("scripts")));
  CHECK(base::WriteFile(prefix.AppendASCII("MANIFEST.yaml"),
                        "name: magician\nversion: 1\n"
                        "target: aarch64-apple-darwin\n"));
  for (const char* name : {"tool-runtime-config.yaml", "magician.bin",
                           "magicutor.bin", "magic-supervisor.bin"}) {
    CHECK(base::WriteFile(prefix.AppendASCII(name), "x"));
  }
  return prefix;
}

TEST(MagicanNativeService, ThePackagedScriptRegistersAndStarts) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath prefix = MakeInstalledPrefix(dir.GetPath());
  const base::FilePath script =
      prefix.AppendASCII("scripts/native-runtime-service.py");
  ASSERT_TRUE(base::WriteFile(script, "# knows --supervisor-args-json\n"));
  const base::FilePath root = dir.GetPath().AppendASCII("Notes");
  TestServiceTools tools;
  ASSERT_TRUE(PrepareRuntimeAndStart(tools, prefix, root, dir.GetPath(), kUid)
                  .has_value());
  ASSERT_EQ(tools.scripts.size(), 1u);
  EXPECT_EQ(tools.scripts[0].first, "/usr/bin/python3");
  EXPECT_EQ(
      tools.scripts[0].second,
      (Args{script.value(), "start", "--prefix", prefix.value(), "--data-dir",
            root.value(), "--supervisor-args-json",
            base::StrCat({"[\"--magician-config\",\"",
                          root.AppendASCII("magician-config.yaml").value(),
                          "\"]"})}));
  EXPECT_TRUE(tools.launchctl_runner.calls.empty());
  EXPECT_TRUE(base::DirectoryExists(root.AppendASCII("logs")));

  tools.script_exit = 2;
  EXPECT_EQ(
      PrepareRuntimeAndStart(tools, prefix, root, dir.GetPath(), kUid).error(),
      "Could not register and start the native backend with the "
      "reviewed data folder: boom");
  tools.host_tools.executables.clear();
  EXPECT_EQ(
      PrepareRuntimeAndStart(tools, prefix, root, dir.GetPath(), kUid).error(),
      "Could not register and start the native backend with the "
      "reviewed data folder: python3 could not be started");
}

TEST(MagicanNativeService, AnExistingRegistrationIsStarted) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath prefix = MakeInstalledPrefix(dir.GetPath());
  const base::FilePath root = dir.GetPath().AppendASCII("Notes");
  const base::FilePath home = dir.GetPath().AppendASCII("home");
  const base::FilePath plist = home.AppendASCII(
      "Library/LaunchAgents/ai.magicbeans.magican.backend.plist");
  ASSERT_TRUE(base::CreateDirectory(plist.DirName()));
  ASSERT_TRUE(base::WriteFile(
      plist, RenderMacosService(prefix, root,
                                {"--magician-config", "/old.yaml",
                                 "--desktop-app", "/Applications/Magican.app"},
                                "/bin")));
  TestServiceTools tools;
  // enable, then kickstart: ensure_service_started.
  ASSERT_TRUE(
      PrepareRuntimeAndStart(tools, prefix, root, home, kUid).has_value());
  ASSERT_EQ(tools.launchctl_runner.calls.size(), 2u);
  EXPECT_EQ(tools.launchctl_runner.calls[0], EnableArgs(kUid));
  EXPECT_EQ(tools.launchctl_runner.calls[1], KickstartArgs(kUid, false));
}

TEST(MagicanNativeService, WithoutOneItWritesThePlistAndBootstraps) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath prefix = MakeInstalledPrefix(dir.GetPath());
  const base::FilePath root = dir.GetPath().AppendASCII("Notes");
  const base::FilePath home = dir.GetPath().AppendASCII("home");
  TestServiceTools tools;
  ASSERT_TRUE(
      PrepareRuntimeAndStart(tools, prefix, root, home, kUid).has_value());
  const base::FilePath plist = home.AppendASCII(
      "Library/LaunchAgents/ai.magicbeans.magican.backend.plist");
  ASSERT_EQ(tools.launchctl_runner.calls.size(), 4u);
  EXPECT_EQ(tools.launchctl_runner.calls[0], BootoutArgs(kUid));
  EXPECT_EQ(tools.launchctl_runner.calls[1], EnableArgs(kUid));
  EXPECT_EQ(tools.launchctl_runner.calls[2], BootstrapArgs(kUid, plist));
  EXPECT_EQ(tools.launchctl_runner.calls[3], KickstartArgs(kUid, true));
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(plist, &written));
  EXPECT_EQ(ParsePlistProgramArguments(written)->items,
            (Args{prefix.AppendASCII("magic-supervisor.bin").value(),
                  "--magician-config",
                  root.AppendASCII("magician-config.yaml").value()}));
}
#endif  // defined(ARCH_CPU_ARM64)

}  // namespace
}  // namespace magican::runtime
