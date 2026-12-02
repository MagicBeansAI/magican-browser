// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/runtime_status.h"

#include <optional>
#include <string>
#include <utility>

#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::runtime {
namespace {

constexpr char kDefaultImage[] = "ghcr.io/magicbeanbs100x/magician:latest";

RuntimeConfig WithEngine(std::string origin) {
  RuntimeConfig config;
  config.engine_base_url = std::move(origin);
  return config;
}

TEST(MagicanRuntimeStatus, EmptyConfigIsTauriDefaults) {
  const RuntimeConfig config = ParseRuntimeConfig("");
  EXPECT_EQ(config.container_image, kDefaultImage);
  EXPECT_TRUE(config.manage_runtime_stack);
  EXPECT_EQ(config.magician_port, 3002);
  EXPECT_EQ(config.magicutor_port, 3003);
  EXPECT_EQ(config.container_name, "magician");
  EXPECT_TRUE(config.host_gateway_enabled);
  // P4-setup-split: loopback by default, LAN only by an explicit opt-in.
  EXPECT_FALSE(config.expose_lan);
  EXPECT_EQ(EngineBaseUrl(config), "http://127.0.0.1:3002");
  EXPECT_FALSE(IsRemoteEngine(config));
  EXPECT_EQ(MagicianHealthUrl(config), GURL("http://127.0.0.1:3002/health"));
  EXPECT_EQ(MagicutorHealthUrl(config), GURL("http://127.0.0.1:3003/health"));
}

TEST(MagicanRuntimeStatus, ReadsTheFieldsGetStatusUses) {
  const RuntimeConfig config = ParseRuntimeConfig(
      "[general]\ncontainer_image = \"img:1\"\n"
      "container_name = \"box\"\n"
      "manage_runtime_stack = false\n"
      "[network]\nmagician_port = 4002\nmagicutor_port = 4003\n"
      "engine_base_url = \"  https://engine.example.com/  \"\n"
      "[host_gateway]\nenabled = false\n");
  EXPECT_EQ(config.container_image, "img:1");
  EXPECT_EQ(config.container_name, "box");
  EXPECT_FALSE(config.host_gateway_enabled);
  EXPECT_FALSE(config.manage_runtime_stack);
  EXPECT_EQ(config.magician_port, 4002);
  EXPECT_EQ(config.magicutor_port, 4003);
  EXPECT_EQ(EngineBaseUrl(config), "https://engine.example.com");
  EXPECT_TRUE(IsRemoteEngine(config));
  EXPECT_EQ(MagicianHealthUrl(config),
            GURL("https://engine.example.com/health"));
  EXPECT_EQ(MagicutorHealthUrl(config), GURL("http://127.0.0.1:4003/health"));
}

// network.expose_lan (P4-setup-split): read as a TOML bool, false when
// absent.
TEST(MagicanRuntimeStatus, ReadsExposeLan) {
  EXPECT_FALSE(
      ParseRuntimeConfig("[network]\nmagician_port = 4002\n").expose_lan);
  EXPECT_TRUE(ParseRuntimeConfig("[network]\nexpose_lan = true\n").expose_lan);
  EXPECT_FALSE(
      ParseRuntimeConfig("[network]\nexpose_lan = false\n").expose_lan);
  const std::optional<RuntimeConfig> strict =
      ParseRuntimeConfigStrictly("[network]\nexpose_lan = true\n");
  ASSERT_TRUE(strict);
  EXPECT_TRUE(strict->expose_lan);
}

TEST(MagicanRuntimeStatus, AnyBadFieldFallsBackToEveryDefault) {
  for (const char* toml : {
           // A path after the origin is refused, as Tauri's config.rs:841.
           "[network]\nengine_base_url = \"https://h.example//\"\n",
           // A relative data folder is refused, as config.rs:732-746.
           "[general]\nruntime_root = \"relative/dir\"\n",
           "[general]\ncontainer_image = 5\nmanage_runtime_stack = false\n",
           "[general]\nmanage_runtime_stack = \"no\"\n",
           "[general]\ncontainer_name = 3\nmanage_runtime_stack = false\n",
           "[host_gateway]\nenabled = \"yes\"\n"
           "[general]\nmanage_runtime_stack = false\n",
           "[network]\nmagician_port = 70000\n",
           "[network]\nmagician_port = \"3002\"\n",
           // A string or a number is not a bool: every default, so never
           // a LAN publish nobody asked for.
           "[network]\nexpose_lan = \"true\"\n",
           "[network]\nexpose_lan = 1\n",
           // validate_engine_base_url: no path, query or credentials, and a
           // remote origin needs TLS.
           "[network]\nengine_base_url = \"http://engine.example.com\"\n",
           "[network]\nengine_base_url = \"https://h.example/api\"\n",
           "[network]\nengine_base_url = \"https://h.example/?q\"\n",
           "[network]\nengine_base_url = \"https://u:p@h.example\"\n",
           "[network]\nengine_base_url = \"ftp://127.0.0.1\"\n",
           "[general]\nmanage_runtime_stack = false\n"
           "[network]\nengine_base_url = \"not a url\"\n",
       }) {
    const RuntimeConfig config = ParseRuntimeConfig(toml);
    EXPECT_TRUE(config.manage_runtime_stack) << toml;
    EXPECT_EQ(config.magician_port, 3002) << toml;
    EXPECT_TRUE(config.engine_base_url.empty()) << toml;
    // Self c1-2050 r1 m5: the strict parse says it did not load.
    EXPECT_FALSE(ParseRuntimeConfigStrictly(toml).has_value()) << toml;
  }
}

// Self c1-2050 r1 m5: a document that does not load is told apart from
// one that says every default, so recreate_loopback never rebuilds the
// container from defaults it did not read.
TEST(MagicanRuntimeStatus, StrictParseTellsAFileThatDoesNotLoad) {
  for (const char* toml : {
           // The settings store's malformed documents.
           "[general]\ncontainer_name = \"box\"\ncontainer_name = \"x\"\n",
           "[general]\ncontainer_name = \"box\n",
           "[general]\ncontainer_name = \"\"\"box\"\"\"\n",
           // A field ParseRuntimeConfig falls back to every default for.
           "[general]\ncontainer_name = \"box\"\n"
           "[container]\nmemory_gb = 2.5\n",
       }) {
    EXPECT_FALSE(ParseRuntimeConfigStrictly(toml).has_value()) << toml;
    // ParseRuntimeConfig still falls back to every default, as Tauri.
    EXPECT_EQ(ParseRuntimeConfig(toml).container_name, "magician") << toml;
  }
  // An empty document, which a missing file reads as, is every default.
  const std::optional<RuntimeConfig> empty = ParseRuntimeConfigStrictly("");
  ASSERT_TRUE(empty.has_value());
  EXPECT_EQ(empty->container_name, "magician");
  EXPECT_EQ(empty->magician_port, 3002);
  const std::optional<RuntimeConfig> named = ParseRuntimeConfigStrictly(
      "[general]\ncontainer_name = \"box\"\ncontainer_image = \"img:1\"\n");
  ASSERT_TRUE(named.has_value());
  EXPECT_EQ(named->container_name, "box");
  EXPECT_EQ(named->container_image, "img:1");
  EXPECT_EQ(ParseRuntimeConfig("[general]\ncontainer_name = \"box\"\n")
                .container_name,
            "box");
}

// P2-02 slice 4b: the managed container's --cpus and --memory.
TEST(MagicanRuntimeStatus, ReadsTheContainerResources) {
  const RuntimeConfig defaults = ParseRuntimeConfig("");
  EXPECT_EQ(defaults.cpu_cores, 2.0);
  EXPECT_EQ(defaults.memory_gb, 4u);
  const RuntimeConfig config =
      ParseRuntimeConfig("[container]\ncpu_cores = 1.5\nmemory_gb = 8\n");
  EXPECT_EQ(config.cpu_cores, 1.5);
  EXPECT_EQ(config.memory_gb, 8u);
  // serde reads an f64 from a TOML integer too.
  EXPECT_EQ(ParseRuntimeConfig("[container]\ncpu_cores = 3\n").cpu_cores, 3.0);
  for (const char* toml : {
           "[container]\ncpu_cores = \"2\"\nmemory_gb = 8\n",
           "[container]\ncpu_cores = -1.0\nmemory_gb = 8\n",
           "[container]\ncpu_cores = nan\nmemory_gb = 8\n",
           "[container]\nmemory_gb = 4294967296\ncpu_cores = 1.0\n",
           "[container]\nmemory_gb = 2.5\ncpu_cores = 1.0\n",
       }) {
    const RuntimeConfig bad = ParseRuntimeConfig(toml);
    EXPECT_EQ(bad.cpu_cores, 2.0) << toml;
    EXPECT_EQ(bad.memory_gb, 4u) << toml;
  }
}

TEST(MagicanRuntimeStatus, LoopbackOriginsAreLocal) {
  EXPECT_FALSE(IsRemoteEngine(WithEngine("http://localhost:3002")));
  EXPECT_FALSE(IsRemoteEngine(WithEngine("http://127.0.0.1:9")));
  EXPECT_TRUE(IsRemoteEngine(WithEngine("https://10.0.0.2")));
  // The url crate's host_str() keeps the brackets too.
  EXPECT_TRUE(IsRemoteEngine(WithEngine("http://[::1]:3002")));
  EXPECT_EQ(ParseRuntimeConfig(
                "[network]\nengine_base_url = \"http://localhost:5000/\"\n")
                .engine_base_url,
            "http://localhost:5000/");
}

TEST(MagicanRuntimeStatus, ManageRuntimeEnvironment) {
  EXPECT_FALSE(ManageRuntimeFromEnv(std::nullopt).has_value());
  for (const char* off : {"0", "false", " OFF ", "No"}) {
    EXPECT_EQ(ManageRuntimeFromEnv(std::string(off)), false) << off;
  }
  for (const char* on : {"", "1", "yes", "anything"}) {
    EXPECT_EQ(ManageRuntimeFromEnv(std::string(on)), true) << on;
  }
}

TEST(MagicanRuntimeStatus, PlacementFollowsGetStatus) {
  const RuntimeConfig local;
  RuntimeConfig unmanaged;
  unmanaged.manage_runtime_stack = false;
  const RuntimeConfig remote = WithEngine("https://engine.example.com");

  EXPECT_EQ(ChoosePlacement(true, local, std::nullopt), Placement::kNative);
  EXPECT_EQ(ChoosePlacement(true, unmanaged, std::nullopt), Placement::kNative);
  EXPECT_EQ(ChoosePlacement(true, remote, std::nullopt), Placement::kExternal);
  EXPECT_EQ(ChoosePlacement(false, local, std::nullopt), Placement::kContainer);
  EXPECT_EQ(ChoosePlacement(false, local, false), Placement::kExternal);
  EXPECT_EQ(ChoosePlacement(false, unmanaged, std::nullopt),
            Placement::kExternal);
  EXPECT_EQ(ChoosePlacement(false, unmanaged, true), Placement::kContainer);
  EXPECT_EQ(ChoosePlacement(false, remote, true), Placement::kExternal);
}

TEST(MagicanRuntimeStatus, ManifestMustDeserializeAndNameNativeServices) {
  constexpr char kNative[] = R"({
    "installed_at": "2026-12-01T00:00:00Z", "platform": "macos",
    "runtime": "Native services",
    "installed_by_us": {"launch_agent": true, "native_prefix": "/x"},
    "pre_existing": {}, "data_dirs": ["/a"], "extra": 1})";
  EXPECT_TRUE(ManifestNamesNativeRuntime(kNative));
  EXPECT_FALSE(ManifestNamesNativeRuntime(R"({
    "installed_at": "t", "platform": "macos", "runtime": "Docker",
    "installed_by_us": {}, "pre_existing": {}, "data_dirs": []})"));
  // A missing required field or a wrong type fails read_manifest().
  EXPECT_FALSE(ManifestNamesNativeRuntime(R"({
    "platform": "macos", "runtime": "Native services",
    "installed_by_us": {}, "pre_existing": {}, "data_dirs": []})"));
  EXPECT_FALSE(ManifestNamesNativeRuntime(R"({
    "installed_at": "t", "platform": "macos", "runtime": "Native services",
    "installed_by_us": {"homebrew": "yes"}, "pre_existing": {},
    "data_dirs": []})"));
  EXPECT_FALSE(ManifestNamesNativeRuntime(R"({
    "installed_at": "t", "platform": "macos", "runtime": "Native services",
    "installed_by_us": {}, "pre_existing": {}, "data_dirs": [1]})"));
  EXPECT_FALSE(ManifestNamesNativeRuntime("not json"));
  EXPECT_FALSE(ManifestNamesNativeRuntime("[]"));
}

TEST(MagicanRuntimeStatus, HealthMatchesCheckServiceHealth) {
  EXPECT_FALSE(IsHealthyResponse(0, std::nullopt));
  EXPECT_FALSE(IsHealthyResponse(503, std::string("{}")));
  EXPECT_FALSE(IsHealthyResponse(302, std::nullopt));
  // An unreadable 2xx body is healthy, as Tauri (health.rs:213); the
  // oversized case is decided by the caller.
  EXPECT_TRUE(IsHealthyResponse(200, std::nullopt));
  EXPECT_TRUE(IsHealthyResponse(200, std::string("not json")));
  EXPECT_TRUE(IsHealthyResponse(204, std::string()));
  EXPECT_TRUE(IsHealthyResponse(200, std::string("{}")));
  EXPECT_TRUE(IsHealthyResponse(200, std::string(R"({"status":"ok"})")));
  EXPECT_TRUE(IsHealthyResponse(200, std::string(R"({"status":"healthy"})")));
  EXPECT_TRUE(IsHealthyResponse(200, std::string(R"({"status":""})")));
  EXPECT_TRUE(IsHealthyResponse(200, std::string(R"({"status":5})")));
  EXPECT_FALSE(IsHealthyResponse(200, std::string(R"({"status":"degraded"})")));
}

TEST(MagicanRuntimeStatus, NativeStatusShape) {
  const RuntimeConfig config;
  const base::DictValue running =
      StatusFor(Placement::kNative, config, true, true);
  EXPECT_EQ(running, base::DictValue()
                         .Set("container_running", true)
                         .Set("container_status", "NativeRunning")
                         .Set("runtime_name", "Native services")
                         .Set("image", kDefaultImage)
                         .Set("health", "healthy")
                         .Set("needs_setup", false)
                         .Set("runtime_managed", true)
                         .Set("exposed_on_network", false)
                         .Set("lan_shared", false)
                         .Set("status_text", base::Value()));
  const base::DictValue partial =
      StatusFor(Placement::kNative, config, false, true);
  EXPECT_EQ(*partial.FindString("container_status"), "NativeStopped");
  EXPECT_EQ(*partial.FindString("health"), "partial");
  EXPECT_EQ(partial.FindBool("container_running"), false);
}

TEST(MagicanRuntimeStatus, ExternalStatusShape) {
  const RuntimeConfig config;
  const base::DictValue down =
      StatusFor(Placement::kExternal, config, false, false);
  EXPECT_EQ(down, base::DictValue()
                      .Set("container_running", false)
                      .Set("container_status", "ServicesUnreachable")
                      .Set("runtime_name", "local services")
                      .Set("image", kDefaultImage)
                      .Set("health", "unreachable")
                      .Set("needs_setup", false)
                      .Set("runtime_managed", false)
                      .Set("exposed_on_network", false)
                      .Set("lan_shared", false)
                      .Set("status_text", base::Value()));
  const base::DictValue up =
      StatusFor(Placement::kExternal, config, true, false);
  EXPECT_EQ(*up.FindString("container_status"), "ExternallyManaged");
  EXPECT_EQ(*up.FindString("health"), "partial");
  // Self c1-2050 r1 nit: every shape carries the container placement's
  // fields.
  EXPECT_EQ(up.FindBool("exposed_on_network"), false);
  EXPECT_EQ(up.FindBool("lan_shared"), false);
  ASSERT_TRUE(up.Find("status_text"));
  EXPECT_TRUE(up.Find("status_text")->is_none());
}

}  // namespace
}  // namespace magican::runtime
