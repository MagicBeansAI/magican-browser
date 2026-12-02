// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/setup_records.h"

#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

class ProbeTools : public HostTools {
 public:
  ProbeTools();
  ~ProbeTools() override;

  bool IsFile(const base::FilePath& path) override {
    return files.contains(path.value());
  }
  bool IsExecutable(const base::FilePath& path) override {
    return IsFile(path);
  }
  std::optional<std::string> PathEnv() override { return "/usr/local/bin"; }
  ToolResult InstallFormula(const base::FilePath&, std::string_view) override {
    return ToolResult();
  }

  std::set<std::string> files;
};

ProbeTools::ProbeTools() = default;
ProbeTools::~ProbeTools() = default;

base::DictValue Dict(std::string_view json) {
  std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  EXPECT_TRUE(dict.has_value()) << json;
  return dict ? std::move(*dict) : base::DictValue();
}

// P2-02 slice 4b (setup.rs:1210-1252).
TEST(MagicanSetupRecords, ContainerManifestRecordsWhatSetupInstalled) {
  const InstallManifest docker = ContainerInstallManifest(
      "2026-12-02T03:04:05Z", "Docker", "img:1", "magician",
      PreExistingState{false, false, false, false},
      /*homebrew_available=*/true, base::FilePath("/Users/a/Notes"));
  const base::DictValue value = InstallManifestValue(docker);
  EXPECT_EQ(*value.FindString("runtime"), "Docker");
  EXPECT_TRUE(*value.FindBoolByDottedPath("installed_by_us.homebrew"));
  EXPECT_EQ(*value.FindStringByDottedPath("installed_by_us.container_runtime"),
            "colima+docker");
  EXPECT_EQ(*value.FindStringByDottedPath("installed_by_us.container_image"),
            "img:1");
  EXPECT_EQ(*value.FindStringByDottedPath("installed_by_us.container_name"),
            "magician");
  EXPECT_FALSE(*value.FindBoolByDottedPath("installed_by_us.launch_agent"));
  EXPECT_EQ(*value.FindStringByDottedPath("installed_by_us.native_prefix"), "");
  EXPECT_EQ((*value.FindList("data_dirs"))[0].GetString(), "/Users/a/Notes");
  // Not the native install, so get_status keeps the container placement.
  EXPECT_FALSE(ManifestNamesNativeRuntime(
      base::WriteJson(value).value_or(std::string())));

  const InstallManifest apple = ContainerInstallManifest(
      "t", "Apple Container", "i", "n",
      PreExistingState{true, false, true, true}, true, base::FilePath("/d"));
  EXPECT_FALSE(apple.installed_by_us.homebrew);
  EXPECT_EQ(apple.installed_by_us.container_runtime, "apple-container");
  const InstallManifest present = ContainerInstallManifest(
      "t", "Docker", "i", "n", PreExistingState(), false, base::FilePath("/d"));
  EXPECT_EQ(present.installed_by_us.container_runtime, "none");
}

TEST(MagicanSetupRecords, NativeManifestIsWhatInstalledByDesktopReads) {
  const InstallManifest manifest = NativeInstallManifest(
      "2026-12-02T03:04:05Z", base::FilePath("/Users/a/.magician"), "0.1.92",
      PreExistingState{false, true, false, true},
      base::FilePath("/Users/a/Notes"));
  const base::DictValue value = InstallManifestValue(manifest);
  EXPECT_EQ(*value.FindString("runtime"), "Native services");
  EXPECT_EQ(*value.FindStringByDottedPath("installed_by_us.native_service"),
            "ai.magicbeans.magican.backend");
  EXPECT_EQ(*value.FindStringByDottedPath("installed_by_us.native_prefix"),
            "/Users/a/.magician");
  EXPECT_FALSE(*value.FindBoolByDottedPath("installed_by_us.launch_agent"));
  EXPECT_FALSE(*value.FindBoolByDottedPath("pre_existing.homebrew"));
  EXPECT_EQ((*value.FindList("data_dirs"))[0].GetString(), "/Users/a/Notes");

  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath path =
      dir.GetPath().AppendASCII("support/install-manifest.json");
  ASSERT_TRUE(WriteInstallManifest(path, manifest).has_value());
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(path, &written));
  // Slice 1's reader accepts it, so get_status sees the native install.
  EXPECT_TRUE(ManifestNamesNativeRuntime(written));
  EXPECT_FALSE(base::PathExists(path.AddExtensionASCII("tmp")));
}

// Slice 5: uninstall reads back what setup (or Tauri) wrote.
TEST(MagicanSetupRecords, ParsedManifestIsWhatWasWritten) {
  InstallManifest manifest = ContainerInstallManifest(
      "2026-12-02T03:04:05Z", "Docker", "ghcr.io/o/app:latest", "magician",
      PreExistingState{false, false, true, false},
      /*homebrew_available=*/true, base::FilePath("/Users/a/Notes"));
  manifest.installed_by_us.launch_agent = true;
  const std::optional<std::string> json =
      base::WriteJson(InstallManifestValue(manifest));
  ASSERT_TRUE(json);
  const std::optional<InstallManifest> parsed = ParseInstallManifest(*json);
  ASSERT_TRUE(parsed);
  EXPECT_EQ(parsed->runtime, "Docker");
  EXPECT_EQ(parsed->installed_by_us.container_runtime, "colima+docker");
  EXPECT_EQ(parsed->installed_by_us.container_image, "ghcr.io/o/app:latest");
  EXPECT_EQ(parsed->installed_by_us.container_name, "magician");
  EXPECT_TRUE(parsed->installed_by_us.homebrew);
  EXPECT_TRUE(parsed->installed_by_us.launch_agent);
  EXPECT_FALSE(parsed->pre_existing.homebrew);
  EXPECT_FALSE(parsed->pre_existing.container_runtime);
  EXPECT_TRUE(parsed->pre_existing.native_backend);
  EXPECT_FALSE(parsed->pre_existing.native_service);
  ASSERT_EQ(parsed->data_dirs.size(), 1u);
  EXPECT_EQ(parsed->data_dirs.front(), "/Users/a/Notes");
}

TEST(MagicanSetupRecords, ParsedManifestFollowsSerdeConservatively) {
  // Missing installed_by_us fields are serde's defaults; missing
  // pre_existing fields read as pre-existing, so nothing is removed for
  // them. Unknown fields are ignored.
  const std::optional<InstallManifest> sparse = ParseInstallManifest(
      R"({"installed_at":"t","platform":"p","runtime":"Native services",)"
      R"("installed_by_us":{},"pre_existing":{},"data_dirs":[],"x":1})");
  ASSERT_TRUE(sparse);
  EXPECT_FALSE(sparse->installed_by_us.homebrew);
  EXPECT_FALSE(sparse->installed_by_us.launch_agent);
  EXPECT_EQ(sparse->installed_by_us.native_prefix, "");
  EXPECT_TRUE(sparse->pre_existing.homebrew);
  EXPECT_TRUE(sparse->pre_existing.container_runtime);
  EXPECT_TRUE(sparse->pre_existing.native_backend);
  EXPECT_TRUE(sparse->pre_existing.native_service);
  // serde fails the whole file on a missing required field or a wrong type.
  for (std::string_view bad : {
           R"({"platform":"p","runtime":"r","installed_by_us":{},)"
           R"("pre_existing":{},"data_dirs":[]})",
           R"({"installed_at":"t","platform":"p","runtime":"r",)"
           R"("installed_by_us":{},"pre_existing":{}})",
           R"({"installed_at":"t","platform":"p","runtime":"r",)"
           R"("installed_by_us":{"launch_agent":"yes"},"pre_existing":{},)"
           R"("data_dirs":[]})",
           R"({"installed_at":"t","platform":"p","runtime":"r",)"
           R"("installed_by_us":{},"pre_existing":{"native_service":1},)"
           R"("data_dirs":[]})",
           R"({"installed_at":"t","platform":"p","runtime":"r",)"
           R"("installed_by_us":{},"pre_existing":{},"data_dirs":[7]})",
           "[]",
           "",
           "not json",
       }) {
    EXPECT_FALSE(ParseInstallManifest(bad)) << bad;
  }
}

TEST(MagicanSetupRecords, TimestampsAreDateUtc) {
  base::Time time;
  ASSERT_TRUE(base::Time::FromUTCString("2026-12-02 03:04:05", &time));
  EXPECT_EQ(Iso8601(time), "2026-12-02T03:04:05Z");
}

TEST(MagicanSetupRecords, EngineOrigins) {
  EXPECT_EQ(NormalizedEngineOrigin("http://127.0.0.1:3002").value(),
            "http://127.0.0.1:3002");
  EXPECT_EQ(NormalizedEngineOrigin("https://engine.example:443/x").value(),
            "https://engine.example");
  EXPECT_EQ(NormalizedEngineOrigin("not a url").error(),
            "The selected Magician server address is invalid");
  EXPECT_EQ(NormalizedEngineOrigin("https://u:p@engine.example").error(),
            "The selected Magician server must be an HTTP(S) origin");
  EXPECT_EQ(NormalizedEngineOrigin("ftp://engine.example").error(),
            "The selected Magician server must be an HTTP(S) origin");
}

TEST(MagicanSetupRecords, MarkIncompleteWritesOnlyCompletionFields) {
  const auto fresh = MarkIncompleteForEngine("", "http://127.0.0.1:3002");
  ASSERT_TRUE(fresh.has_value());
  base::DictValue state = Dict(*fresh);
  EXPECT_EQ(*state.FindInt("schema_version"), 1);
  EXPECT_EQ(*state.FindString("engine_origin"), "http://127.0.0.1:3002");
  EXPECT_TRUE(state.Find("workspace_scope")->is_none());
  EXPECT_FALSE(*state.FindBool("completed"));
  EXPECT_TRUE(*state.FindBool("setup_started"));
  EXPECT_TRUE(state.FindList("configured_setups")->empty());

  constexpr char kExisting[] =
      R"({"schema_version":1,"selected_features":["a"],)"
      R"("configured_setups":["gmail"],"engine_origin":"https://e.x",)"
      R"("workspace_scope":"s","completed":true,"setup_started":false,)"
      R"("bootstrap":{"model_id":"m","activation_required":true}})";
  state = Dict(*MarkIncompleteForEngine(kExisting, "https://e.x"));
  // The same origin keeps its configured setups and every other field.
  EXPECT_EQ(state.FindList("configured_setups")->size(), 1u);
  EXPECT_EQ(state.FindList("selected_features")->size(), 1u);
  EXPECT_EQ(*state.FindStringByDottedPath("bootstrap.model_id"), "m");
  EXPECT_TRUE(state.Find("workspace_scope")->is_none());
  EXPECT_FALSE(*state.FindBool("completed"));
  EXPECT_TRUE(*state.FindBool("setup_started"));
  // A new origin clears them.
  state = Dict(*MarkIncompleteForEngine(kExisting, "https://other.x"));
  EXPECT_TRUE(state.FindList("configured_setups")->empty());
  EXPECT_EQ(*state.FindString("engine_origin"), "https://other.x");

  EXPECT_EQ(
      MarkIncompleteForEngine(R"({"schema_version":2})", "https://e.x").error(),
      "Unsupported onboarding state version 2");
  EXPECT_EQ(MarkIncompleteForEngine("[]", "https://e.x").error(),
            "Failed to parse onboarding choices");
}

TEST(MagicanSetupRecords, MarkOnboardingIncompleteOnDisk) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  ASSERT_TRUE(MarkOnboardingIncomplete(dir.GetPath(), "http://127.0.0.1:3002/")
                  .has_value());
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(
      dir.GetPath().AppendASCII("config/onboarding.json"), &written));
  EXPECT_EQ(*Dict(written).FindString("engine_origin"),
            "http://127.0.0.1:3002");
  EXPECT_FALSE(MarkOnboardingIncomplete(dir.GetPath(), "nope").has_value());
}

// The check setup runs before anything changes writes nothing; the write
// that follows stores the text it returned.
TEST(MagicanSetupRecords, OnboardingMarkedIncompleteWritesNothing) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath path =
      dir.GetPath().AppendASCII("config/onboarding.json");
  base::expected<std::string, std::string> next =
      OnboardingMarkedIncomplete(dir.GetPath(), "http://127.0.0.1:3002/");
  ASSERT_TRUE(next.has_value()) << next.error();
  EXPECT_FALSE(base::PathExists(path));
  EXPECT_EQ(*Dict(*next).FindString("engine_origin"), "http://127.0.0.1:3002");

  ASSERT_TRUE(base::CreateDirectory(path.DirName()));
  ASSERT_TRUE(base::WriteFile(path, "{not json"));
  EXPECT_EQ(OnboardingMarkedIncomplete(dir.GetPath(), "http://127.0.0.1:3002/")
                .error(),
            "Failed to parse onboarding choices");
  std::string unchanged;
  ASSERT_TRUE(base::ReadFileToString(path, &unchanged));
  EXPECT_EQ(unchanged, "{not json");

  ASSERT_TRUE(WriteOnboardingState(dir.GetPath(), *next).has_value());
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(path, &written));
  EXPECT_EQ(written, *next);
}

TEST(MagicanSetupRecords, SnapshotOfWhatAlreadyExists) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  ProbeTools tools;
  tools.files = {"/opt/homebrew/bin/brew", "/usr/local/bin/container",
                 "/Users/a/Library/LaunchAgents/x.plist"};
  std::set<std::string> versions_ok = {"/opt/homebrew/bin/brew",
                                       "/usr/local/bin/container"};
  const PreExistingState state = SnapshotPreExisting(
      tools, dir.GetPath(),
      base::FilePath("/Users/a/Library/LaunchAgents/x.plist"),
      [&versions_ok](const base::FilePath& program) {
        return versions_ok.contains(program.value());
      });
  EXPECT_TRUE(state.homebrew);
  EXPECT_TRUE(state.container_runtime);
  // An empty prefix directory is not a native backend.
  EXPECT_FALSE(state.native_backend);
  EXPECT_TRUE(state.native_service);

  versions_ok.clear();
  const PreExistingState none =
      SnapshotPreExisting(tools, base::FilePath(), base::FilePath(),
                          [&versions_ok](const base::FilePath& program) {
                            return versions_ok.contains(program.value());
                          });
  EXPECT_FALSE(none.homebrew);
  EXPECT_FALSE(none.container_runtime);
  EXPECT_FALSE(none.native_service);
}

}  // namespace
}  // namespace magican::runtime
