// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/desktop_config.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/json/json_reader.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

base::Value Args(std::string_view config_json) {
  std::optional<base::Value> config =
      base::JSONReader::Read(config_json, base::JSON_PARSE_RFC);
  EXPECT_TRUE(config.has_value()) << config_json;
  return base::Value(base::DictValue().Set(
      "config", config ? std::move(*config) : base::Value()));
}

std::optional<DesktopConfig> Parse(std::string_view config_json) {
  const base::Value args = Args(config_json);
  return ParseRestartWithNewConfigArgs(&args);
}

// The field's text in `document`, through G2's reader.
std::optional<std::string> Field(std::string_view document,
                                 std::string_view section,
                                 std::string_view key) {
  const std::optional<settings::SettingsValue> value =
      settings::ReadSettingsValue(document, section, key);
  if (!value) {
    return std::nullopt;
  }
  return value->text;
}

TEST(MagicanDesktopConfig, TheSchemaIsTaurisFieldList) {
  // Tauri's 62, and network.expose_lan (P4-setup-split).
  EXPECT_EQ(kDesktopConfigFields.size(), 63u);
  for (const ConfigFieldSpec& spec : kDesktopConfigFields) {
    EXPECT_NE(spec.section, "api_keys");
  }
}

TEST(MagicanDesktopConfig, ArgumentsAreExactlyConfig) {
  EXPECT_FALSE(ParseRestartWithNewConfigArgs(nullptr).has_value());
  const base::Value none;
  EXPECT_FALSE(ParseRestartWithNewConfigArgs(&none).has_value());
  const base::Value empty(base::Value::Type::DICT);
  EXPECT_FALSE(ParseRestartWithNewConfigArgs(&empty).has_value());
  base::Value extra = Args("{}");
  extra.GetDict().Set("other", 1);
  EXPECT_FALSE(ParseRestartWithNewConfigArgs(&extra).has_value());
  const base::Value not_a_dict(
      base::DictValue().Set("config", base::ListValue()));
  EXPECT_FALSE(ParseRestartWithNewConfigArgs(&not_a_dict).has_value());
  EXPECT_TRUE(Parse("{}").has_value());
}

// serde refuses a known field of the wrong type and drops unknown ones.
TEST(MagicanDesktopConfig, FieldsNeedTheirSerdeType) {
  EXPECT_FALSE(Parse(R"({"general":{"launch_at_login":"yes"}})").has_value());
  EXPECT_FALSE(Parse(R"({"general":{"container_name":null}})").has_value());
  EXPECT_FALSE(Parse(R"({"network":{"magician_port":70000}})").has_value());
  EXPECT_FALSE(Parse(R"({"network":{"magician_port":-1}})").has_value());
  EXPECT_FALSE(Parse(R"({"network":{"magician_port":3002.5}})").has_value());
  EXPECT_FALSE(Parse(R"({"container":{"cpu_cores":"2"}})").has_value());
  EXPECT_FALSE(Parse(R"({"orb":{"wake_phrases":["hey",1]}})").has_value());
  EXPECT_FALSE(Parse(R"({"general":null})").has_value());
  EXPECT_FALSE(Parse(R"({"voice":[]})").has_value());
  EXPECT_TRUE(Parse(R"({"general":{"runtime_root":null},"network":
      {"engine_base_url":null},"orb":{"resting_x":null},
      "unknown":{"x":1},"api_keys":{"openai_api_key":"placeholder"},
      "voice":{"unknown":true}})")
                  .has_value());
}

TEST(MagicanDesktopConfig, WritesEachKindAsToml) {
  const std::optional<DesktopConfig> config = Parse(R"({
      "general": {"launch_at_login": false, "container_name": "box \"1\"",
                  "runtime_root": "  /Users/a/Data  "},
      "container": {"cpu_cores": 2, "memory_gb": 8},
      "orb": {"leash_minutes": 3000000000, "wake_phrases": ["hey", "yo"]},
      "updates": {"auto_check": true}})");
  ASSERT_TRUE(config.has_value());
  const std::string document = DesktopConfigDocument(*config, "");
  EXPECT_EQ(document,
            "[general]\n"
            "launch_at_login = false\n"
            "container_name = \"box \\\"1\\\"\"\n"
            "runtime_root = \"/Users/a/Data\"\n"
            "\n"
            "[container]\n"
            "cpu_cores = 2.0\n"
            "memory_gb = 8\n"
            "\n"
            "[orb]\n"
            "leash_minutes = 3000000000\n"
            "wake_phrases = [\"hey\", \"yo\"]\n"
            "\n"
            "[updates]\n"
            "auto_check = true\n");
  EXPECT_EQ(config->runtime_root, "/Users/a/Data");
}

TEST(MagicanDesktopConfig, AnEmptyDataFolderIsNone) {
  const std::optional<DesktopConfig> config =
      Parse(R"({"general":{"runtime_root":"   "}})");
  ASSERT_TRUE(config.has_value());
  EXPECT_FALSE(config->runtime_root.has_value());
  EXPECT_EQ(DesktopConfigDocument(*config, ""), "");
}

// preserve_runtime_orb_placement and preserve_shared_voice_mode_mirror.
TEST(MagicanDesktopConfig, OrbPlacementAndVoiceModeComeFromTheFile) {
  const std::optional<DesktopConfig> config = Parse(R"({
      "voice": {"voice_mode": "page", "output_muted": true},
      "orb": {"resting_x": 1.5, "resting_y": 2, "dock_y": 9,
              "hotkey": "Alt+Space"}})");
  ASSERT_TRUE(config.has_value());
  const std::string current =
      "[voice]\nvoice_mode = \"live\"\n\n[orb]\nresting_x = 640.0\n"
      "expanded_y = 12\n";
  const std::string document = DesktopConfigDocument(*config, current);
  EXPECT_EQ(Field(document, "voice", "voice_mode"), "live");
  EXPECT_EQ(Field(document, "voice", "output_muted"), "true");
  EXPECT_EQ(Field(document, "orb", "resting_x"), "640.0");
  EXPECT_EQ(Field(document, "orb", "expanded_y"), "12");
  // Absent from the file, so absent here too, whatever the page sent.
  EXPECT_EQ(Field(document, "orb", "resting_y"), std::nullopt);
  EXPECT_EQ(Field(document, "orb", "dock_y"), std::nullopt);
  EXPECT_EQ(Field(document, "orb", "hotkey"), "Alt+Space");
}

// P4-setup-split (C2 review C-1): Settings' save keeps the LAN opt-in
// from the file, whatever the page sent, so a restart with a new config
// never drops it or turns it on.
TEST(MagicanDesktopConfig, ExposeLanComesFromTheFile) {
  const std::optional<DesktopConfig> on_page = Parse(R"({
      "network": {"magician_port": 4002, "expose_lan": true}})");
  ASSERT_TRUE(on_page.has_value());
  // Absent from the file: absent here too, so the default (off).
  const std::string fresh = DesktopConfigDocument(*on_page, "");
  EXPECT_EQ(Field(fresh, "network", "expose_lan"), std::nullopt);
  EXPECT_FALSE(ParseRuntimeConfig(fresh).expose_lan);

  // On in the file: kept, though the page left it out.
  const std::optional<DesktopConfig> without = Parse(R"({
      "network": {"magician_port": 4002}})");
  ASSERT_TRUE(without.has_value());
  const std::string kept = DesktopConfigDocument(
      *without, "[network]\nmagician_port = 3002\nexpose_lan = true\n");
  EXPECT_EQ(Field(kept, "network", "expose_lan"), "true");
  EXPECT_EQ(Field(kept, "network", "magician_port"), "4002");
  EXPECT_TRUE(ParseRuntimeConfig(kept).expose_lan);

  // Off in the file: the page cannot turn it on.
  const std::string off =
      DesktopConfigDocument(*on_page, "[network]\nexpose_lan = false\n");
  EXPECT_EQ(Field(off, "network", "expose_lan"), "false");

  // A value of the wrong type is refused, as serde refuses it.
  EXPECT_FALSE(Parse(R"({"network":{"expose_lan":"yes"}})").has_value());
}

TEST(MagicanDesktopConfig, ValidatesTheEngineThenTheDataFolder) {
  EXPECT_EQ(DesktopConfigError(*Parse("{}")), std::nullopt);
  EXPECT_EQ(DesktopConfigError(*Parse(R"({"network":
          {"engine_base_url":"http://engine.example"},
          "general":{"runtime_root":"relative"}})")),
            "Remote Magician engines require HTTPS");
  EXPECT_EQ(DesktopConfigError(*Parse(R"({"network":
          {"engine_base_url":" https://engine.example/ "}})")),
            std::nullopt);
  EXPECT_EQ(DesktopConfigError(*Parse(
                R"({"network":{"engine_base_url":"http://127.0.0.1:9"}})")),
            std::nullopt);
  EXPECT_EQ(DesktopConfigError(*Parse(R"({"general":{"runtime_root":"rel"}})")),
            "Magician data folder must be an absolute path");
}

TEST(MagicanDesktopConfig, EngineChangeIsTheEngineOrigin) {
  EXPECT_FALSE(EngineChangedBetween("", "[general]\nprevent_sleep = false\n"));
  EXPECT_TRUE(EngineChangedBetween("", "[network]\nmagician_port = 4000\n"));
  EXPECT_TRUE(EngineChangedBetween(
      "", "[network]\nengine_base_url = \"https://e.example\"\n"));
  EXPECT_FALSE(EngineChangedBetween(
      "[network]\nengine_base_url = \"https://e.example/\"\n",
      "[network]\nengine_base_url = \"https://e.example\"\n"));
}

// What the save writes parses back to the fields the lifecycle reads.
TEST(MagicanDesktopConfig, TheDocumentReadsBackAsTheRuntimeConfig) {
  const std::optional<DesktopConfig> config = Parse(R"({
      "general": {"container_image": "img:2", "manage_runtime_stack": false},
      "network": {"magician_port": 4002, "magicutor_port": 4003},
      "host_gateway": {"enabled": false}})");
  ASSERT_TRUE(config.has_value());
  const RuntimeConfig parsed =
      ParseRuntimeConfig(DesktopConfigDocument(*config, ""));
  EXPECT_EQ(parsed.container_image, "img:2");
  EXPECT_FALSE(parsed.manage_runtime_stack);
  EXPECT_EQ(parsed.magician_port, 4002);
  EXPECT_EQ(parsed.magicutor_port, 4003);
  EXPECT_FALSE(parsed.host_gateway_enabled);
}

}  // namespace
}  // namespace magican::runtime
