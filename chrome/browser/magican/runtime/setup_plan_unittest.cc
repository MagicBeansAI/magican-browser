// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/setup_plan.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/files/file_path.h"
#include "base/json/json_reader.h"
#include "base/test/bind.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/native_package.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::runtime {
namespace {

base::Value Json(std::string_view json) {
  std::optional<base::Value> value =
      base::JSONReader::Read(json, base::JSON_PARSE_RFC);
  CHECK(value);
  return std::move(*value);
}

SetupSelection Select(SetupPlacement placement,
                      std::optional<std::string> engine_url,
                      std::optional<std::string> data_root) {
  return SetupSelection{placement, std::move(engine_url), std::move(data_root)};
}

TEST(MagicanSetupPlan, PlacementIdsAreSerdeSnakeCase) {
  for (SetupPlacement placement :
       {SetupPlacement::kManagedContainer, SetupPlacement::kNativeInstall,
        SetupPlacement::kExistingLocal, SetupPlacement::kRemote}) {
    EXPECT_EQ(SetupPlacementFromId(SetupPlacementId(placement)), placement);
  }
  EXPECT_EQ(SetupPlacementId(SetupPlacement::kNativeInstall), "native_install");
  EXPECT_FALSE(SetupPlacementFromId("NativeInstall").has_value());
}

TEST(MagicanSetupPlan, ApplyArgumentsAreTheScreensSelection) {
  const base::Value args =
      Json(R"({"selection":{"placement":"remote","engine_url":"https://e.x",)"
           R"("data_root":null}})");
  const std::optional<SetupSelection> selection = ParseApplySetupArgs(&args);
  ASSERT_TRUE(selection.has_value());
  EXPECT_EQ(selection->placement, SetupPlacement::kRemote);
  EXPECT_EQ(selection->engine_url, "https://e.x");
  EXPECT_FALSE(selection->data_root.has_value());

  for (std::string_view refused : {
           R"({})",
           R"({"selection":{"engine_url":null}})",
           R"({"selection":{"placement":"cloud"}})",
           R"({"selection":{"placement":"remote","engine_url":3}})",
           R"({"selection":{"placement":"remote","extra":1}})",
           R"({"selection":{"placement":"remote"},"extra":1})",
           R"([])",
       }) {
    const base::Value value = Json(refused);
    EXPECT_FALSE(ParseApplySetupArgs(&value).has_value()) << refused;
  }
  EXPECT_FALSE(ParseApplySetupArgs(nullptr).has_value());
}

TEST(MagicanSetupPlan, ApproveAndFinishArguments) {
  const base::Value approve =
      Json(R"({"selection":{"placement":"native_install","engine_url":null,)"
           R"("data_root":"/Users/a/Notes"},"replaceExistingContainer":true})");
  const std::optional<ApproveSetupArgs> parsed =
      ParseApproveSetupArgs(&approve);
  ASSERT_TRUE(parsed.has_value());
  EXPECT_EQ(parsed->selection.placement, SetupPlacement::kNativeInstall);
  EXPECT_EQ(parsed->selection.data_root, "/Users/a/Notes");
  EXPECT_TRUE(parsed->replace_existing_container);

  const base::Value null_replace =
      Json(R"({"selection":{"placement":"native_install"},)"
           R"("replaceExistingContainer":null})");
  ASSERT_TRUE(ParseApproveSetupArgs(&null_replace).has_value());
  EXPECT_FALSE(
      ParseApproveSetupArgs(&null_replace)->replace_existing_container);
  const base::Value bad_replace =
      Json(R"({"selection":{"placement":"native_install"},)"
           R"("replaceExistingContainer":"yes"})");
  EXPECT_FALSE(ParseApproveSetupArgs(&bad_replace).has_value());

  EXPECT_FALSE(ParseFinishSetupArgs(nullptr)->capabilities_completed);
  const base::Value finish =
      Json(R"({"capabilitiesCompleted":true,"continueWithAssistant":false})");
  ASSERT_TRUE(ParseFinishSetupArgs(&finish).has_value());
  EXPECT_TRUE(ParseFinishSetupArgs(&finish)->capabilities_completed);
  const base::Value bad_finish = Json(R"({"capabilitiesCompleted":1})");
  EXPECT_FALSE(ParseFinishSetupArgs(&bad_finish).has_value());
}

// A relay-hosted engine is reached at its label host, an ordinary HTTPS
// origin with no port. Connect needs no other setting for it.
TEST(MagicanSetupPlan, RemoteAcceptsAHostedLabelOrigin) {
  const auto hosted = ConfiguredForSelection(
      RuntimeConfig(), Select(SetupPlacement::kRemote,
                              "https://uvgmhdcagkovedbf.a.test", std::nullopt));
  ASSERT_TRUE(hosted.has_value());
  EXPECT_EQ(hosted->engine_base_url, "https://uvgmhdcagkovedbf.a.test");
  EXPECT_FALSE(hosted->manage_runtime_stack);
  EXPECT_FALSE(hosted->expose_lan);
  EXPECT_TRUE(IsRemoteEngine(*hosted));
}

// setup.rs:1399-1419 and the other branches of configured_for_selection.
TEST(MagicanSetupPlan, ConfiguredForSelection) {
  const RuntimeConfig current;
  const auto remote = ConfiguredForSelection(
      current,
      Select(SetupPlacement::kRemote, "https://engine.example", std::nullopt));
  ASSERT_TRUE(remote.has_value());
  EXPECT_EQ(remote->engine_base_url, "https://engine.example");
  EXPECT_FALSE(remote->manage_runtime_stack);
  EXPECT_TRUE(IsRemoteEngine(*remote));

  EXPECT_EQ(ConfiguredForSelection(
                current, Select(SetupPlacement::kRemote,
                                "http://engine.example", std::nullopt))
                .error(),
            "Remote Magican engines require HTTPS");
  EXPECT_EQ(ConfiguredForSelection(
                current, Select(SetupPlacement::kRemote, "  ", std::nullopt))
                .error(),
            "Enter the remote backend HTTPS URL");
  EXPECT_EQ(ConfiguredForSelection(
                current, Select(SetupPlacement::kRemote,
                                "http://127.0.0.1:3002", std::nullopt))
                .error(),
            "A remote backend must use a non-loopback URL");
  EXPECT_EQ(ConfiguredForSelection(
                current, Select(SetupPlacement::kExistingLocal,
                                "https://engine.example", std::nullopt))
                .error(),
            "An existing local backend must use a loopback URL");

  const auto local = ConfiguredForSelection(
      current,
      Select(SetupPlacement::kExistingLocal, std::nullopt, std::nullopt));
  ASSERT_TRUE(local.has_value());
  EXPECT_TRUE(local->engine_base_url.empty());
  EXPECT_FALSE(local->manage_runtime_stack);

  RuntimeConfig was_remote;
  was_remote.engine_base_url = "https://engine.example";
  was_remote.manage_runtime_stack = false;
  const auto native = ConfiguredForSelection(
      was_remote,
      Select(SetupPlacement::kNativeInstall, std::nullopt, " /Users/a/N "));
  ASSERT_TRUE(native.has_value());
  EXPECT_TRUE(native->engine_base_url.empty());
  EXPECT_FALSE(native->manage_runtime_stack);
  EXPECT_EQ(native->runtime_root, "/Users/a/N");
  const auto container = ConfiguredForSelection(
      was_remote,
      Select(SetupPlacement::kManagedContainer, std::nullopt, std::nullopt));
  ASSERT_TRUE(container.has_value());
  EXPECT_TRUE(container->manage_runtime_stack);

  EXPECT_EQ(
      ConfiguredForSelection(current, Select(SetupPlacement::kManagedContainer,
                                             std::nullopt, "relative/notes"))
          .error(),
      "Magican data folder must be an absolute path");
}

TEST(MagicanSetupPlan, CurrentPlacementAndContainerChange) {
  RuntimeConfig config;
  EXPECT_EQ(CurrentSetupPlacement(config, false),
            SetupPlacement::kManagedContainer);
  EXPECT_EQ(CurrentSetupPlacement(config, true),
            SetupPlacement::kNativeInstall);
  config.manage_runtime_stack = false;
  EXPECT_EQ(CurrentSetupPlacement(config, false),
            SetupPlacement::kExistingLocal);
  config.engine_base_url = "https://engine.example";
  EXPECT_EQ(CurrentSetupPlacement(config, true), SetupPlacement::kRemote);

  const RuntimeConfig managed;
  RuntimeConfig moved = managed;
  EXPECT_FALSE(ManagedContainerConfigurationChanged(managed, false, moved));
  moved.runtime_root = "/Users/a/Other";
  EXPECT_TRUE(ManagedContainerConfigurationChanged(managed, false, moved));
  EXPECT_TRUE(ManagedContainerConfigurationChanged(managed, true, managed));
}

TEST(MagicanSetupPlan, ConfigEditsWriteTheThreeFields) {
  RuntimeConfig next;
  next.runtime_root = "/Users/a/Notes";
  next.manage_runtime_stack = false;
  next.engine_base_url = "https://engine.example";
  const std::vector<settings::SettingsFieldEdit> edits = SetupConfigEdits(next);
  const auto written = settings::EditSettingsFields(
      "[general]\nmanage_runtime_stack = true\n", edits);
  ASSERT_TRUE(written.has_value());
  EXPECT_EQ(*written,
            "[general]\nmanage_runtime_stack = false\n"
            "runtime_root = \"/Users/a/Notes\"\n"
            "[network]\nengine_base_url = \"https://engine.example\"\n");
  const RuntimeConfig parsed = ParseRuntimeConfig(*written);
  EXPECT_EQ(parsed.runtime_root, next.runtime_root);
  EXPECT_EQ(parsed.engine_base_url, next.engine_base_url);
  EXPECT_FALSE(parsed.manage_runtime_stack);

  const RuntimeConfig defaults;
  const auto cleared =
      settings::EditSettingsFields(*written, SetupConfigEdits(defaults));
  ASSERT_TRUE(cleared.has_value());
  EXPECT_EQ(*cleared, "[general]\nmanage_runtime_stack = true\n[network]\n");
}

// P4-setup-split: the selection's LAN opt-in. Absent or null is off; it is
// a bool; and only the managed container takes it (C2 review M-3).
TEST(MagicanSetupPlan, ExposeLanIsTheManagedContainersOnly) {
  const base::Value absent = Json(
      R"({"selection":{"placement":"managed_container","data_root":"/d"}})");
  ASSERT_TRUE(ParseApplySetupArgs(&absent).has_value());
  EXPECT_FALSE(ParseApplySetupArgs(&absent)->expose_lan);

  const base::Value on =
      Json(R"({"selection":{"placement":"managed_container",)"
           R"("data_root":"/d","expose_lan":true}})");
  ASSERT_TRUE(ParseApplySetupArgs(&on).has_value());
  EXPECT_TRUE(ParseApplySetupArgs(&on)->expose_lan);
  const base::Value approve =
      Json(R"({"selection":{"placement":"managed_container",)"
           R"("data_root":"/d","expose_lan":true},)"
           R"("replaceExistingContainer":true})");
  ASSERT_TRUE(ParseApproveSetupArgs(&approve).has_value());
  EXPECT_TRUE(ParseApproveSetupArgs(&approve)->selection.expose_lan);

  for (std::string_view refused : {
           R"({"selection":{"placement":"managed_container",)"
           R"("expose_lan":"true"}})",
           R"({"selection":{"placement":"managed_container",)"
           R"("expose_lan":1}})",
           R"({"selection":{"placement":"native_install",)"
           R"("expose_lan":true}})",
           R"({"selection":{"placement":"existing_local",)"
           R"("engine_url":"http://127.0.0.1:3002","expose_lan":true}})",
           R"({"selection":{"placement":"remote",)"
           R"("engine_url":"https://e.x","expose_lan":true}})",
       }) {
    const base::Value value = Json(refused);
    EXPECT_FALSE(ParseApplySetupArgs(&value).has_value()) << refused;
  }
  // Off is fine for any placement.
  const base::Value remote_off =
      Json(R"({"selection":{"placement":"remote","engine_url":"https://e.x",)"
           R"("expose_lan":false}})");
  EXPECT_TRUE(ParseApplySetupArgs(&remote_off).has_value());
}

// The opt-in reaches the config only for the managed container; any other
// placement turns it off. A change of it recreates the container (C2
// review C-1), and the edits save it.
TEST(MagicanSetupPlan, ExposeLanIsConfiguredSavedAndCounted) {
  RuntimeConfig current;
  current.runtime_root = "/Users/a/Notes";
  SetupSelection share = Select(SetupPlacement::kManagedContainer, std::nullopt,
                                std::string("/Users/a/Notes"));
  share.expose_lan = true;
  base::expected<RuntimeConfig, std::string> shared =
      ConfiguredForSelection(current, share);
  ASSERT_TRUE(shared.has_value());
  EXPECT_TRUE(shared->expose_lan);
  EXPECT_TRUE(ManagedContainerConfigurationChanged(current, false, *shared));
  RuntimeConfig same = current;
  same.expose_lan = true;
  EXPECT_FALSE(ManagedContainerConfigurationChanged(same, false, *shared));

  current.expose_lan = true;
  for (SetupPlacement placement :
       {SetupPlacement::kNativeInstall, SetupPlacement::kExistingLocal}) {
    const base::expected<RuntimeConfig, std::string> other =
        ConfiguredForSelection(current, Select(placement, std::nullopt,
                                               std::string("/Users/a/Notes")));
    ASSERT_TRUE(other.has_value());
    EXPECT_FALSE(other->expose_lan);
  }

  const auto written = settings::EditSettingsFields(
      "[network]\nmagician_port = 3002\n", SetupConfigEdits(*shared));
  ASSERT_TRUE(written.has_value());
  EXPECT_TRUE(ParseRuntimeConfig(*written).expose_lan);
  RuntimeConfig off = *shared;
  off.expose_lan = false;
  const auto cleared =
      settings::EditSettingsFields(*written, SetupConfigEdits(off));
  ASSERT_TRUE(cleared.has_value());
  EXPECT_EQ(cleared->find("expose_lan"), std::string::npos);
  EXPECT_FALSE(ParseRuntimeConfig(*cleared).expose_lan);
}

TEST(MagicanSetupPlan, LanConsentLineSaysTheChange) {
  RuntimeConfig loopback;
  loopback.magician_port = 4002;
  RuntimeConfig shared = loopback;
  shared.expose_lan = true;
  EXPECT_EQ(LanConsentLine(loopback, loopback), std::nullopt);
  EXPECT_EQ(LanConsentLine(shared, shared), std::nullopt);
  EXPECT_EQ(LanConsentLine(loopback, shared),
            "Magican will be reachable from other devices on your network "
            "on port 4002.");
  EXPECT_EQ(LanConsentLine(shared, loopback),
            "Magican will be reachable from this Mac only.");
}

// finish_setup hands off to the configured server's own /setup.
TEST(MagicanSetupPlan, HandoffIsTheServersSetupRoute) {
  RuntimeConfig local;
  local.magician_port = 4002;
  EXPECT_EQ(SetupHandoffUrl(local), GURL("http://127.0.0.1:4002/setup"));
  RuntimeConfig remote;
  remote.engine_base_url = "https://engine.example/";
  EXPECT_EQ(SetupHandoffUrl(remote), GURL("https://engine.example/setup"));
}

// C2 review M-6: Connect's texts name no vendor for the outer gate.
TEST(MagicanSetupPlan, ConnectTextsAreVendorNeutral) {
  for (std::string_view text : {std::string_view(kRemoteEnrollMessage),
                                std::string_view(kRemoteVerifiedMessage),
                                std::string_view(kLocalConnectedMessage)}) {
    EXPECT_EQ(text.find("Cloudflare"), std::string_view::npos) << text;
  }
}

// C1, 3 Dec: before any LAN share the runtime asks the credential broker
// for the owner-only server settings with the stored session. Only a 2xx
// from it allows the share.
TEST(MagicanSetupPlan, LanShareNeedsTheOwnerRead) {
  RuntimeConfig config;
  config.magician_port = 4002;
  const std::optional<base::DictValue> payload = base::JSONReader::ReadDict(
      LanOwnerReadPayload(config), base::JSON_PARSE_RFC);
  ASSERT_TRUE(payload);
  EXPECT_EQ(*payload, base::DictValue()
                          .Set("op", "fetch")
                          .Set("method", "GET")
                          .Set("url",
                               "http://127.0.0.1:4002/api/magician/v2/server/"
                               "settings")
                          .Set("origin", "http://127.0.0.1:4002")
                          .Set("read_session", true));

  int calls = 0;
  std::string seen;
  const auto broker = [&calls, &seen](std::optional<std::string> reply) {
    return base::BindLambdaForTesting(
        [&calls, &seen, reply](std::string sent) -> std::optional<std::string> {
          ++calls;
          seen = std::move(sent);
          return reply;
        });
  };
  // The installation owner's session: the body carries device_reach
  // (server_settings_get_handler shows it only to the owner). Allowed.
  constexpr char kOwnerReply[] =
      R"({"ok":true,"status":200,"body":)"
      R"("{\"device_reach\":{\"lan_enabled\":false}}"})";
  EXPECT_EQ(LanOwnerRefusal(config, broker(kOwnerReply)), std::nullopt);
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(seen, LanOwnerReadPayload(config));
  // Another signed-in identity also gets a 2xx, but no device_reach: not
  // the owner (C2 re-check N-3).
  EXPECT_EQ(LanOwnerRefusal(config,
                            broker(R"({"ok":true,"status":200,"body":"{}"})")),
            "Sign in as the owner to share Magican on your network.");
  EXPECT_EQ(LanOwnerRefusal(config, broker(R"({"ok":true,"status":204})")),
            std::string(kLanNeedsOwnerText));
  // The caller's own text (C1 04:05, restart_with_new_config).
  EXPECT_EQ(LanOwnerRefusal(config, broker(R"({"ok":true,"status":401})"),
                            kLanRestartNeedsOwnerText),
            "Sign in as the owner to keep sharing on your network, or turn "
            "off sharing to save.");
  // No session (the server says 401), not the owner (403), any other
  // status, an encoded or non-JSON body, a broker refusal, an unreadable
  // reply, or no broker at all: refused with the fixed text.
  for (const std::optional<std::string>& reply :
       {std::optional<std::string>(R"({"ok":true,"status":401})"),
        std::optional<std::string>(R"({"ok":true,"status":200,"body":"e30=",)"
                                   R"("body_encoding":"base64"})"),
        std::optional<std::string>(
            R"({"ok":true,"status":200,"body":"not json"})"),
        std::optional<std::string>(R"({"ok":true,"status":403,"body":)"
                                   R"("{\"device_reach\":{}}"})"),
        std::optional<std::string>(R"({"ok":true,"status":403})"),
        std::optional<std::string>(R"({"ok":true,"status":500})"),
        std::optional<std::string>(R"({"ok":true})"),
        std::optional<std::string>(
            R"({"ok":false,"error":"authorization_required"})"),
        std::optional<std::string>("not json"), std::optional<std::string>()}) {
    EXPECT_EQ(LanOwnerRefusal(config, broker(reply)),
              "Sign in as the owner to share Magican on your network.");
  }
  EXPECT_EQ(LanOwnerRefusal(config, CredentialBroker()),
            std::string(kLanNeedsOwnerText));
  EXPECT_FALSE(LanOwnerReadSucceeded(std::nullopt));
}

// C1, 3 Dec (C2 re-check N-1) and Opus r2 I-2: a share only onto the
// running server's identity, its effective data folder. A share asked onto
// a new folder is refused, never dropped; an empty root and the default
// folder written out are the same server.
TEST(MagicanSetupPlan, AShareOnlyOntoTheSameDataFolder) {
  // RuntimeRootDir without an environment override: the root, else the
  // default.
  const auto data_folder = [](const RuntimeConfig& config) {
    return config.runtime_root.empty()
               ? base::FilePath("/Users/a/MagicianNotes")
               : base::FilePath(config.runtime_root);
  };
  RuntimeConfig current;
  current.runtime_root = "/Users/a/Notes";
  current.expose_lan = true;

  // A new folder, sharing asked: refused with the fixed text.
  SetupSelection moved = Select(SetupPlacement::kManagedContainer, std::nullopt,
                                std::string("/Volumes/Disk/N"));
  moved.expose_lan = true;
  const base::expected<RuntimeConfig, std::string> next =
      ConfiguredForSelection(current, moved);
  ASSERT_TRUE(next.has_value());
  // Kept as asked: the runner refuses it (it is not silently turned off).
  EXPECT_TRUE(next->expose_lan);
  EXPECT_FALSE(SameServerIdentity(current, *next, data_folder));
  EXPECT_EQ(LanIdentityRefusal(current, *next, data_folder),
            "Turn off sharing to move the data folder. Share the new server "
            "after you sign in to it.");

  // A new folder with sharing off: allowed, and the consent says so.
  moved.expose_lan = false;
  const base::expected<RuntimeConfig, std::string> off =
      ConfiguredForSelection(current, moved);
  ASSERT_TRUE(off.has_value());
  EXPECT_EQ(LanIdentityRefusal(current, *off, data_folder), std::nullopt);
  EXPECT_EQ(LanConsentLine(current, *off),
            "Magican will be reachable from this Mac only.");

  // The same folder, however spelled: allowed.
  SetupSelection kept = Select(SetupPlacement::kManagedContainer, std::nullopt,
                               std::string("  /Users/a/Notes/ "));
  kept.expose_lan = true;
  const base::expected<RuntimeConfig, std::string> same =
      ConfiguredForSelection(current, kept);
  ASSERT_TRUE(same.has_value());
  EXPECT_TRUE(SameServerIdentity(current, *same, data_folder));
  EXPECT_EQ(LanIdentityRefusal(current, *same, data_folder), std::nullopt);

  // Opus r2 I-2: no runtime_root in magician.toml, and the page sends the
  // default folder it was shown. The same server: the share is allowed and
  // kept, not reset.
  RuntimeConfig unset_root;
  SetupSelection share_default =
      Select(SetupPlacement::kManagedContainer, std::nullopt,
             std::string("/Users/a/MagicianNotes"));
  share_default.expose_lan = true;
  const base::expected<RuntimeConfig, std::string> shared =
      ConfiguredForSelection(unset_root, share_default);
  ASSERT_TRUE(shared.has_value());
  EXPECT_TRUE(shared->expose_lan);
  EXPECT_TRUE(SameServerIdentity(unset_root, *shared, data_folder));
  EXPECT_EQ(LanIdentityRefusal(unset_root, *shared, data_folder), std::nullopt);
  EXPECT_EQ(LanConsentLine(unset_root, *shared),
            "Magican will be reachable from other devices on your network "
            "on port 3002.");
}

// The two setup pages' placements do not overlap and cover all four.
TEST(MagicanSetupPlan, EachPageHasItsPlacements) {
  for (SetupPlacement placement : kRunPlacements) {
    EXPECT_FALSE(std::ranges::contains(kConnectPlacements, placement));
  }
  EXPECT_EQ(kRunPlacements.size() + kConnectPlacements.size(), 4u);
}

TEST(MagicanSetupPlan, RuntimeRootPrecedence) {
  RuntimeConfig config;
  const base::FilePath home("/Users/a");
  const base::FilePath support("/Users/a/Library/Application Support/x");
  std::optional<std::string> root_dir;
  std::optional<std::string> storage;
  auto env = [&](std::string_view key) -> std::optional<std::string> {
    return key == "MAGICIAN_ROOT_DIR" ? root_dir : storage;
  };
  EXPECT_EQ(RuntimeRootDir(env, config, home, support).value(),
            "/Users/a/MagicianNotes");
  EXPECT_EQ(RuntimeRootDir(env, config, base::FilePath(), support), support);
  config.runtime_root = "/Volumes/Notes";
  EXPECT_EQ(RuntimeRootDir(env, config, home, support).value(),
            "/Volumes/Notes");
  storage = " /storage ";
  EXPECT_EQ(RuntimeRootDir(env, config, home, support).value(), "/storage");
  root_dir = "/root";
  EXPECT_EQ(RuntimeRootDir(env, config, home, support).value(), "/root");

  EXPECT_EQ(NativeRuntimeRoot(config, base::FilePath("/env")).value(),
            "/Volumes/Notes");
  EXPECT_EQ(NativeRuntimeRoot(RuntimeConfig(), base::FilePath("/env")).value(),
            "/env");
}

TEST(MagicanSetupPlan, OptionsShape) {
  RuntimeConfig config;
  const base::DictValue options =
      SetupOptionsValue(config, false, base::FilePath("/Users/a/MagicianNotes"),
                        NativeOption{false, "No native backend package"});
  EXPECT_EQ(*options.FindString("platform"), "macos");
  EXPECT_EQ(*options.FindString("current_placement"), "managed_container");
  EXPECT_EQ(*options.FindString("current_engine_url"), "http://127.0.0.1:3002");
  EXPECT_EQ(*options.FindString("data_root"), "/Users/a/MagicianNotes");
  EXPECT_EQ(options.FindBool("expose_lan"), false);
  EXPECT_EQ(options.FindInt("magician_port"), 3002);
  const base::ListValue* placements = options.FindList("placements");
  ASSERT_TRUE(placements);
  ASSERT_EQ(placements->size(), 4u);
  const base::DictValue& native = (*placements)[0].GetDict();
  EXPECT_EQ(*native.FindString("id"), "native_install");
  EXPECT_FALSE(*native.FindBool("available"));
  EXPECT_EQ(*native.FindString("unavailable_reason"),
            "No native backend package");
  EXPECT_FALSE(*native.FindBool("recommended"));
  const base::DictValue& managed = (*placements)[1].GetDict();
  EXPECT_EQ(*managed.FindString("id"), "managed_container");
  // Available since P2-02 slice 4b, and recommended without a native
  // package, as placement_options (setup.rs:101-108).
  EXPECT_TRUE(*managed.FindBool("available"));
  EXPECT_TRUE(*managed.FindBool("recommended"));
  EXPECT_TRUE(managed.Find("unavailable_reason")->is_none());
  EXPECT_EQ(*(*placements)[2].GetDict().FindString("id"), "existing_local");
  EXPECT_EQ(*(*placements)[3].GetDict().FindString("id"), "remote");

  const base::DictValue available = SetupOptionsValue(
      config, true, base::FilePath("/n"), NativeOption{true, std::nullopt});
  EXPECT_EQ(*available.FindString("current_placement"), "native_install");
  EXPECT_TRUE(*(*available.FindList("placements"))[0].GetDict().FindBool(
      "recommended"));
  EXPECT_FALSE(*(*available.FindList("placements"))[1].GetDict().FindBool(
      "recommended"));
}

// The native hardware gate (C2 F-3) refuses only the native option, with
// the script's text; the managed container stays available and becomes
// the recommended one.
TEST(MagicanSetupPlan, HardwareGateLeavesTheContainerAvailable) {
  HostHardware small;
  small.memory_bytes = kNativeMinimumMemoryBytes - 1;
  const std::optional<std::string> refusal = NativeHardwareRefusal(small);
  ASSERT_TRUE(refusal);
  const base::DictValue options =
      SetupOptionsValue(RuntimeConfig(), false, base::FilePath("/n"),
                        NativeOption{false, refusal});
  const base::ListValue& placements = *options.FindList("placements");
  const base::DictValue& native = placements[0].GetDict();
  EXPECT_EQ(*native.FindString("id"), "native_install");
  EXPECT_FALSE(*native.FindBool("available"));
  EXPECT_EQ(*native.FindString("unavailable_reason"),
            "Local setup requires at least 16 GB of memory");
  const base::DictValue& managed = placements[1].GetDict();
  EXPECT_EQ(*managed.FindString("id"), "managed_container");
  EXPECT_TRUE(*managed.FindBool("available"));
  EXPECT_TRUE(*managed.FindBool("recommended"));
  EXPECT_TRUE(managed.Find("unavailable_reason")->is_none());
  for (size_t i = 2; i < placements.size(); ++i) {
    EXPECT_TRUE(*placements[i].GetDict().FindBool("available"));
  }
}

TEST(MagicanSetupPlan, ProgressIsSerdesExternallyTaggedStep) {
  const base::DictValue ready = SetupProgressValue(
      SetupStep::kReady, 1.0, "Magican on this Mac is ready.");
  EXPECT_EQ(*ready.FindString("step"), "Ready");
  EXPECT_EQ(*ready.FindDouble("progress"), 1.0);
  EXPECT_EQ(*ready.FindString("message"), "Magican on this Mac is ready.");
  const base::DictValue failed = SetupFailedValue("broke");
  EXPECT_EQ(*failed.FindDict("step")->FindString("Failed"), "broke");
  EXPECT_EQ(*failed.FindDouble("progress"), 0.0);
  EXPECT_EQ(*failed.FindString("message"), "broke");
  // execute_setup's steps say more in the message than in Failed.
  const base::DictValue pull = SetupFailedValue("boom", "Pull failed: boom");
  EXPECT_EQ(*pull.FindDict("step")->FindString("Failed"), "boom");
  EXPECT_EQ(*pull.FindString("message"), "Pull failed: boom");
}

TEST(MagicanSetupPlan, ConsentSummariesAndPlan) {
  const std::vector<HostPrerequisitePlanItem> missing = {
      {"homebrew", "Homebrew", false},
      {"python3", "Python 3", false},
      {"node", "Node.js and npm", true},
  };
  EXPECT_EQ(ContainerConsentSummary(missing, "Docker", true, true, true),
            (std::vector<std::string>{
                "Install Homebrew (macOS package manager)",
                "Install Python 3 on this Mac",
                "Set up the Docker container runtime",
                "Download the Magican backend container image",
                "Recreate the existing backend container with the selected "
                "data folder and settings",
                "Create local data directories",
                "Create private, persistent container credential custody "
                "outside the data folder",
                "Start backend services",
            }));
  EXPECT_EQ(
      NativeConsentSummary("1.2.3", "/pkg", true, missing, true,
                           base::FilePath("/Users/a/Notes")),
      (std::vector<std::string>{
          "Install native Magican backend 1.2.3 from /pkg",
          "Install source prerequisites and shared skill/bot software, then "
          "build once in debug mode",
          "Verify and install the locally built package; leave existing "
          "runtime data unchanged",
          "Install Homebrew on this Mac",
          "Install Python 3 on this Mac",
          "Replace the existing native backend only after the package "
          "verifies",
          "Keep notes, chats, tasks, and settings in /Users/a/Notes",
          "Register the backend with this operating system so it starts "
          "without a terminal",
          "Start the Magican backend and Magicutor, then verify their "
          "health",
      }));

  InstallPlan plan;
  plan.needs_homebrew = true;
  plan.runtime_name = "Native services";
  plan.needs_runtime_install = true;
  plan.host_prerequisites = missing;
  plan.summary = {"a"};
  const base::DictValue start =
      SetupStartValue("install", &plan, false, kNativeReviewMessage);
  EXPECT_EQ(*start.FindString("next_action"), "install");
  const base::DictValue* value = start.FindDict("install_plan");
  ASSERT_TRUE(value);
  EXPECT_TRUE(*value->FindBool("needs_homebrew"));
  EXPECT_EQ(*value->FindString("runtime_name"), "Native services");
  EXPECT_EQ(value->FindList("host_prerequisites")->size(), 3u);
  EXPECT_EQ(*(*value->FindList("host_prerequisites"))[1].GetDict().FindString(
                "label"),
            "Python 3");
  EXPECT_FALSE(*value->FindBool("replaces_existing_container"));
  EXPECT_EQ(value->FindList("summary")->size(), 1u);
  const base::DictValue none =
      SetupStartValue("authenticate", nullptr, false, kLocalConnectedMessage);
  EXPECT_TRUE(none.Find("install_plan")->is_none());
}

TEST(MagicanSetupPlan, CloudflareAccessLocation) {
  EXPECT_TRUE(IsCloudflareAccessLocation(
      302, "https://team.cloudflareaccess.com/cdn-cgi/access/login"));
  EXPECT_TRUE(
      IsCloudflareAccessLocation(307, "https://CloudflareAccess.com/x"));
  EXPECT_FALSE(
      IsCloudflareAccessLocation(200, "https://team.cloudflareaccess.com/"));
  EXPECT_FALSE(
      IsCloudflareAccessLocation(302, "http://team.cloudflareaccess.com/"));
  EXPECT_FALSE(
      IsCloudflareAccessLocation(302, "https://evilcloudflareaccess.com/"));
  EXPECT_FALSE(IsCloudflareAccessLocation(302, "/cdn-cgi/access/login"));
  EXPECT_FALSE(IsCloudflareAccessLocation(302, std::nullopt));
}

}  // namespace
}  // namespace magican::runtime
