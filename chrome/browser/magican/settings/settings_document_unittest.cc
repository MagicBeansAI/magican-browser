// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings/settings_document.h"

#include <stdint.h>

#include <string>

#include "base/files/file_path.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::settings {

TEST(SettingsDocumentTest, SelectsOnlyAnUnambiguousConfiguredEngine) {
  EXPECT_EQ(
      "https://engine.example:8443",
      ReadEngineBaseUrl(
          "[network]\nengine_base_url = 'https://engine.example:8443'\n"));
  EXPECT_EQ("https://engine.example",
            ReadEngineBaseUrl(
                "network.engine_base_url = \"https://engine.example\"\n"));
  EXPECT_TRUE(ReadEngineBaseUrl(
      "network = {}\n[network]\nengine_base_url = 'https://engine.example'\n")
                  .empty());
  EXPECT_TRUE(ReadEngineBaseUrl(
      "network.engine_base_url = 'https://engine.example'\n"
      "[network]\nengine_base_url = 'https://other.example'\n")
                  .empty());
}
namespace {

base::FilePath Installed() {
  return base::FilePath("/Library/Magician/magician-macos-speech-helper.bin");
}

std::string Frame(std::string_view payload) {
  const uint32_t length = static_cast<uint32_t>(payload.size());
  std::string out(sizeof(length), '\0');
  out[0] = static_cast<char>(length & 0xff);
  out[1] = static_cast<char>((length >> 8) & 0xff);
  out[2] = static_cast<char>((length >> 16) & 0xff);
  out[3] = static_cast<char>((length >> 24) & 0xff);
  out.append(payload);
  return out;
}

TEST(MagicanSettingsDocument, ReadsTheSelectedEngineConfiguration) {
  EXPECT_EQ(ReadSettingsEngineUrl(""), "http://127.0.0.1:3002");
  EXPECT_EQ(ReadSettingsEngineUrl("[network]\nmagician_port = 5174\n"),
            "http://127.0.0.1:5174");
  EXPECT_EQ(ReadSettingsEngineUrl(
                "[network]\nmagician_port = 5174\n"
                "engine_base_url = \"https://engine.example:8443\"\n"),
            "https://engine.example:8443");
  EXPECT_FALSE(ReadSettingsEngineUrl("[network]\nengine_base_url = 123\n"));
  EXPECT_FALSE(ReadSettingsEngineUrl("[network]\nmagician_port = 65536\n"));
}

TEST(MagicanSettingsDocument, StoresTheOrbPlacementItIsGiven) {
  // The Settings command copies live AppState coordinates before it dials.
  // A later orb-drag save sends the new value and this store keeps it.
  auto applied = ApplySetSettings("[orb]\nresting_x = 0.2\n",
                                  "[orb]\nresting_x = 0.9\n", Installed());
  ASSERT_TRUE(applied.has_value()) << DocumentErrorText(applied.error());
  EXPECT_NE(applied->document.find("resting_x = 0.9"), std::string::npos);
  EXPECT_EQ(applied->document.find("resting_x = 0.2"), std::string::npos);
  EXPECT_FALSE(applied->gesture);
  EXPECT_FALSE(applied->mic);
  EXPECT_FALSE(applied->shortcut);
  EXPECT_FALSE(applied->keep_awake);
}

TEST(MagicanSettingsDocument, StoresTheVoiceModeItIsGiven) {
  auto applied = ApplySetSettings("[voice]\nvoice_mode = \"talk\"\n",
                                  "[voice]\nvoice_mode = \"type\"\n",
                                  Installed());
  ASSERT_TRUE(applied.has_value()) << DocumentErrorText(applied.error());
  EXPECT_NE(applied->document.find("voice_mode = \"type\""), std::string::npos);
}

TEST(MagicanSettingsDocument, KeepsApiKeysWhenTheCallerOmitsThem) {
  constexpr char kCurrent[] =
      "[general]\nprevent_sleep = true\n\n"
      "[api_keys]\nopenai_api_key = \"sk-live\"\n";
  auto applied = ApplySetSettings(kCurrent, "[general]\nprevent_sleep = false\n",
                                  Installed());
  ASSERT_TRUE(applied.has_value()) << DocumentErrorText(applied.error());
  EXPECT_NE(applied->document.find("openai_api_key = \"sk-live\""),
            std::string::npos);
  EXPECT_NE(applied->document.find("prevent_sleep = false"), std::string::npos);
  EXPECT_TRUE(applied->keep_awake);
}

TEST(MagicanSettingsDocument, KeepsTheOnDiskApiKeysWhenValuesMatch) {
  constexpr char kCurrent[] = "[api_keys]\nopenai_api_key = \"sk-live\"\n";
  auto applied = ApplySetSettings(
      kCurrent, "[api_keys]\nopenai_api_key = 'sk-live'\n", Installed());
  ASSERT_TRUE(applied.has_value()) << DocumentErrorText(applied.error());
  EXPECT_NE(applied->document.find("openai_api_key = \"sk-live\""),
            std::string::npos);
  EXPECT_EQ(applied->document.find("openai_api_key = 'sk-live'"),
            std::string::npos);
}

TEST(MagicanSettingsDocument, RejectsAChangedApiKey) {
  auto applied = ApplySetSettings(
      "[api_keys]\nopenai_api_key = \"sk-live\"\n",
      "[api_keys]\nopenai_api_key = \"sk-other\"\n", Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kApiKeys);
  EXPECT_EQ(std::string(DocumentErrorText(applied.error())).find("sk-other"),
            std::string::npos);
}

TEST(MagicanSettingsDocument, RejectsADottedApiKey) {
  auto applied = ApplySetSettings(
      "", "api_keys.openai_api_key = \"sk-sneak\"\n", Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kApiKeys);
  EXPECT_EQ(std::string(DocumentErrorText(applied.error())).find("sk-sneak"),
            std::string::npos);
}

TEST(MagicanSettingsDocument, RejectsADottedSpeechPath) {
  auto applied = ApplySetSettings(
      "",
      "host_gateway.macos_speech_helper_bin = \"/tmp/not-the-helper\"\n",
      Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kSpeechHelper);
}

TEST(MagicanSettingsDocument, RejectsAnApiKeysInlineTable) {
  auto applied = ApplySetSettings(
      "", "api_keys = { openai_api_key = \"sk-inline\" }\n", Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kApiKeys);
  EXPECT_EQ(std::string(DocumentErrorText(applied.error())).find("sk-inline"),
            std::string::npos);
}

TEST(MagicanSettingsDocument, RejectsANestedApiKeysTable) {
  auto applied = ApplySetSettings(
      "", "[api_keys.openai]\nkey = \"sk-nest\"\n", Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kApiKeys);
  EXPECT_EQ(std::string(DocumentErrorText(applied.error())).find("sk-nest"),
            std::string::npos);
}

TEST(MagicanSettingsDocument, RejectsAnApiKeysArrayTable) {
  auto applied = ApplySetSettings(
      "", "[[api_keys]]\nopenai_api_key = \"sk-row\"\n", Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kApiKeys);
  EXPECT_EQ(std::string(DocumentErrorText(applied.error())).find("sk-row"),
            std::string::npos);
}

TEST(MagicanSettingsDocument, GetDoesNotReturnADottedApiKey) {
  SettingsResponse response = RespondToSettingsRequest(
      "api_keys.openai_api_key = \"sk-sneak\"\n", "{\"op\":\"get\"}",
      Installed());
  EXPECT_FALSE(response.write);
  EXPECT_EQ(response.json.find("sk-sneak"), std::string::npos);
  EXPECT_NE(response.json.find("api_keys are not accepted"), std::string::npos);
}

TEST(MagicanSettingsDocument, RejectsAHostGatewayInlineTable) {
  auto applied = ApplySetSettings(
      "",
      "host_gateway = { macos_speech_helper_bin = \"/tmp/not-the-helper\" }\n",
      Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kMalformed);
  EXPECT_EQ(std::string(DocumentErrorText(applied.error()))
                .find("/tmp/not-the-helper"),
            std::string::npos);
}

TEST(MagicanSettingsDocument, ApiKeysCopiedFromEofKeepANewline) {
  constexpr char kCurrent[] = "[api_keys]\nopenai_api_key = \"sk-live\"";
  constexpr char kProposed[] =
      "[voice]\nvoice_mode = \"talk\"\n\n"
      "[api_keys]\nopenai_api_key = \"sk-live\"\n\n"
      "[general]\nprevent_sleep = false\n";
  auto applied = ApplySetSettings(kCurrent, kProposed, Installed());
  ASSERT_TRUE(applied.has_value()) << DocumentErrorText(applied.error());
  EXPECT_EQ(applied->document.find("sk-live\"[general]"), std::string::npos);
  EXPECT_NE(applied->document.find("sk-live\"\n"), std::string::npos);
  EXPECT_NE(applied->document.find("voice_mode = \"talk\""), std::string::npos);
  EXPECT_NE(applied->document.find("prevent_sleep = false"), std::string::npos);
}

TEST(MagicanSettingsDocument, RejectsADottedKeyThatRepeatsATableKey) {
  auto applied = ApplySetSettings(
      "",
      "general.prevent_sleep = true\n[general]\nprevent_sleep = false\n",
      Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kMalformed);
}

TEST(MagicanSettingsDocument, AFileSizedDocumentThatOverflowsTheFrameIsNotWritten) {
  const size_t marks = kMaxSettingsDocumentBytes - 32;
  std::string request = "{\"op\":\"set\",\"document\":\"v=\\\"";
  request.append(marks, 'a');
  request += "\\\"\"}";
  SettingsResponse response =
      RespondToSettingsRequest("", request, Installed());
  EXPECT_FALSE(response.write);
  EXPECT_TRUE(response.document.empty());
  EXPECT_LT(response.json.size(), 80u);
  EXPECT_NE(response.json.find("settings document is too large"),
            std::string::npos);
  EXPECT_EQ(response.json.find("aaa"), std::string::npos);
}

TEST(MagicanSettingsDocument, RejectsAddingApiKeys) {
  auto applied = ApplySetSettings(
      "[general]\nprevent_sleep = true\n",
      "[api_keys]\nopenai_api_key = \"\"\n", Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kApiKeys);
}

TEST(MagicanSettingsDocument, DropsAnEmptyApiKeysSection) {
  auto applied = ApplySetSettings(
      "[general]\nprevent_sleep = true\n", "[api_keys]\n", Installed());
  ASSERT_TRUE(applied.has_value()) << DocumentErrorText(applied.error());
  EXPECT_EQ(applied->document.find("[api_keys]"), std::string::npos);
}

TEST(MagicanSettingsDocument, GetStripsApiKeys) {
  constexpr char kCurrent[] =
      "# keep me\n[general]\nprevent_sleep = true\n\n"
      "[api_keys]\nopenai_api_key = \"sk-live\"\n\n"
      "[voice]\nvoice_mode = \"talk\"\n";
  auto visible = SettingsForCaller(kCurrent);
  ASSERT_TRUE(visible.has_value());
  EXPECT_EQ(visible->find("sk-live"), std::string::npos);
  EXPECT_EQ(visible->find("[api_keys]"), std::string::npos);
  EXPECT_NE(visible->find("# keep me"), std::string::npos);
  EXPECT_NE(visible->find("voice_mode = \"talk\""), std::string::npos);
}

TEST(MagicanSettingsDocument, SetResponseHidesApiKeysButTheFileKeepsThem) {
  constexpr char kCurrent[] = "[api_keys]\nopenai_api_key = \"sk-live\"\n";
  const std::string request =
      std::string("{\"op\":\"set\",\"document\":\"[general]\\nprevent_sleep = false\\n\"}");
  SettingsResponse response =
      RespondToSettingsRequest(kCurrent, request, Installed());
  EXPECT_TRUE(response.write);
  EXPECT_NE(response.document.find("sk-live"), std::string::npos);
  EXPECT_EQ(response.json.find("sk-live"), std::string::npos);
  EXPECT_NE(response.json.find("\"ok\":true"), std::string::npos);
  EXPECT_NE(response.json.find("\"keep_awake\":true"), std::string::npos);
}

TEST(MagicanSettingsDocument, GetResponseHidesApiKeys) {
  constexpr char kCurrent[] =
      "[general]\nprevent_sleep = true\n\n"
      "[api_keys]\nopenai_api_key = \"sk-live\"\n";
  SettingsResponse response =
      RespondToSettingsRequest(kCurrent, "{\"op\":\"get\"}", Installed());
  EXPECT_FALSE(response.write);
  EXPECT_EQ(response.json.find("sk-live"), std::string::npos);
  EXPECT_NE(response.json.find("prevent_sleep"), std::string::npos);
}

TEST(MagicanSettingsDocument, RejectsAnExtraRequestKey) {
  SettingsResponse response = RespondToSettingsRequest(
      "", "{\"op\":\"get\",\"extra\":true}", Installed());
  EXPECT_FALSE(response.write);
  EXPECT_NE(response.json.find("settings document is malformed"),
            std::string::npos);
}

TEST(MagicanSettingsDocument, RejectsAPresencePathAndDoesNotEchoIt) {
  constexpr char kProposed[] =
      "[host_gateway]\nmacos_presence_host_bin = \"/tmp/presence-host\"\n";
  auto applied = ApplySetSettings("", kProposed, Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kPresenceHelper);
  const std::string request =
      std::string("{\"op\":\"set\",\"document\":") +
      "\"[host_gateway]\\nmacos_presence_host_bin = \\\"/tmp/presence-host\\\"\\n\"}";
  SettingsResponse response = RespondToSettingsRequest("", request, Installed());
  EXPECT_FALSE(response.write);
  EXPECT_NE(response.json.find("presence helper path is not allowed"),
            std::string::npos);
  EXPECT_EQ(response.json.find("/tmp/presence-host"), std::string::npos);
}

TEST(MagicanSettingsDocument, AllowsAnEmptyPresencePath) {
  auto applied = ApplySetSettings(
      "", "[host_gateway]\nmacos_presence_host_bin = \"\"\n", Installed());
  EXPECT_TRUE(applied.has_value()) << DocumentErrorText(applied.error());
}

TEST(MagicanSettingsDocument, RejectsASpeechPathThatIsNotInstalled) {
  auto applied = ApplySetSettings(
      "",
      "[host_gateway]\nmacos_speech_helper_bin = \"/tmp/not-the-helper\"\n",
      Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kSpeechHelper);
  EXPECT_EQ(std::string(DocumentErrorText(applied.error()))
                .find("/tmp/not-the-helper"),
            std::string::npos);
}

TEST(MagicanSettingsDocument, AllowsAnEmptySpeechPath) {
  auto applied = ApplySetSettings(
      "", "[host_gateway]\nmacos_speech_helper_bin = \"\"\n", base::FilePath());
  EXPECT_TRUE(applied.has_value()) << DocumentErrorText(applied.error());
}

TEST(MagicanSettingsDocument, AllowsTheInstalledSpeechPath) {
  auto applied = ApplySetSettings(
      "",
      "[host_gateway]\nmacos_speech_helper_bin = "
      "\"/Library/Magician/magician-macos-speech-helper.bin\"\n",
      Installed());
  EXPECT_TRUE(applied.has_value()) << DocumentErrorText(applied.error());
}

TEST(MagicanSettingsDocument, RejectsAnySpeechPathWhenNothingIsInstalled) {
  auto applied = ApplySetSettings(
      "",
      "[host_gateway]\nmacos_speech_helper_bin = "
      "\"/Library/Magician/magician-macos-speech-helper.bin\"\n",
      base::FilePath());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kSpeechHelper);
}

TEST(MagicanSettingsDocument, CommentsAndUnknownKeysSurvive) {
  constexpr char kCurrent[] = "# keep me\n[general]\nprevent_sleep = true\n";
  constexpr char kProposed[] =
      "# keep me\n[general]\nprevent_sleep = false\ncustom = \"stay\"\n\n"
      "[updates]\nextra = { a = 1 }\n";
  auto applied = ApplySetSettings(kCurrent, kProposed, Installed());
  ASSERT_TRUE(applied.has_value()) << DocumentErrorText(applied.error());
  EXPECT_NE(applied->document.find("# keep me"), std::string::npos);
  EXPECT_NE(applied->document.find("custom = \"stay\""), std::string::npos);
  EXPECT_NE(applied->document.find("extra = { a = 1 }"), std::string::npos);
}

TEST(MagicanSettingsDocument, RejectsAnInlineTableInASectionWeRead) {
  auto applied =
      ApplySetSettings("", "[orb]\nhotkey = { a = 1 }\n", Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kMalformed);
}

TEST(MagicanSettingsDocument, RejectsADuplicateKey) {
  auto applied = ApplySetSettings(
      "", "[general]\nprevent_sleep = true\nprevent_sleep = false\n",
      Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kMalformed);
}

TEST(MagicanSettingsDocument, RejectsAnUnclosedString) {
  auto applied =
      ApplySetSettings("", "[voice]\nvoice_mode = \"talk\n", Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kMalformed);
}

TEST(MagicanSettingsDocument, RejectsAMultilineString) {
  auto applied =
      ApplySetSettings("", "[voice]\nvoice_mode = \"\"\"talk\"\"\"\n",
                       Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kMalformed);
}

TEST(MagicanSettingsDocument, RejectsNul) {
  std::string text = "[general]\nprevent_sleep = true\n";
  text.push_back('\0');
  auto applied = ApplySetSettings("", text, Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kMalformed);
}

TEST(MagicanSettingsDocument, RejectsADocumentOverTheCap) {
  const std::string text(kMaxSettingsDocumentBytes + 1, 'a');
  auto applied = ApplySetSettings("", text, Installed());
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error(), DocumentError::kTooLarge);
}

TEST(MagicanSettingsDocument, MalformedResponseDoesNotEchoTheDocument) {
  SettingsResponse response = RespondToSettingsRequest(
      "", "{\"op\":\"set\",\"document\":\"not-toml secret-marker\"}",
      Installed());
  EXPECT_FALSE(response.write);
  EXPECT_EQ(response.json.find("secret-marker"), std::string::npos);
  EXPECT_NE(response.json.find("settings document is malformed"),
            std::string::npos);
}

TEST(MagicanSettingsDocument, WakeEnabledHintsGestureAndMic) {
  auto applied = ApplySetSettings("[orb]\nwake_enabled = false\n",
                                  "[orb]\nwake_enabled = true\n", Installed());
  ASSERT_TRUE(applied.has_value());
  EXPECT_TRUE(applied->gesture);
  EXPECT_TRUE(applied->mic);
  EXPECT_FALSE(applied->shortcut);
  EXPECT_FALSE(applied->keep_awake);
}

TEST(MagicanSettingsDocument, HotkeyHintsShortcutOnly) {
  auto applied = ApplySetSettings("[orb]\nhotkey = \"Alt+Space\"\n",
                                  "[orb]\nhotkey = \"Alt+S\"\n", Installed());
  ASSERT_TRUE(applied.has_value());
  EXPECT_TRUE(applied->shortcut);
  EXPECT_FALSE(applied->gesture);
  EXPECT_FALSE(applied->mic);
  EXPECT_FALSE(applied->keep_awake);
}

TEST(MagicanSettingsDocument, ScreenChordHintsShortcut) {
  auto applied = ApplySetSettings(
      "[general]\nscreen_ask_shortcut = \"shift+alt+s\"\n",
      "[general]\nscreen_ask_shortcut = \"shift+alt+x\"\n", Installed());
  ASSERT_TRUE(applied.has_value());
  EXPECT_TRUE(applied->shortcut);
  EXPECT_FALSE(applied->keep_awake);
}

TEST(MagicanSettingsDocument, FrameRejectsTrailingBytes) {
  const SettingsFrame frame = ParseSettingsFrame(Frame("{\"op\":\"get\"}") + "x");
  EXPECT_EQ(frame.status, FrameStatus::kTrailing);
  EXPECT_STREQ(FrameStatusText(frame.status),
               "trailing bytes after the settings frame");
}

TEST(MagicanSettingsDocument, FrameRejectsADeclaredLengthPastTheCap) {
  std::string bytes(sizeof(uint32_t), '\0');
  const uint32_t length = static_cast<uint32_t>(kMaxSettingsFrameBytes + 1);
  bytes[0] = static_cast<char>(length & 0xff);
  bytes[1] = static_cast<char>((length >> 8) & 0xff);
  bytes[2] = static_cast<char>((length >> 16) & 0xff);
  bytes[3] = static_cast<char>((length >> 24) & 0xff);
  EXPECT_EQ(ParseSettingsFrame(bytes).status, FrameStatus::kTooLarge);
}

TEST(MagicanSettingsDocument, FrameRejectsAShortBuffer) {
  EXPECT_EQ(ParseSettingsFrame("ab").status, FrameStatus::kMalformed);
  std::string short_frame = Frame("{\"op\":\"get\"}");
  short_frame.pop_back();
  EXPECT_EQ(ParseSettingsFrame(short_frame).status, FrameStatus::kMalformed);
}

TEST(MagicanSettingsDocument, FrameAcceptsOnePayload) {
  const std::string bytes = Frame("{\"op\":\"get\"}");
  const SettingsFrame frame = ParseSettingsFrame(bytes);
  EXPECT_EQ(frame.status, FrameStatus::kOk);
  EXPECT_EQ(frame.payload, "{\"op\":\"get\"}");
}

TEST(MagicanSettingsDocument, ReadsOneFieldForTheRuntime) {
  const char kDocument[] =
      "network.magicutor_port = 3005\n"
      "[general]\ncontainer_image = \"img\\u0041\"\n"
      "manage_runtime_stack = false\n"
      "[api_keys]\nopenai = \"secret\"\n";
  const auto image = ReadSettingsValue(kDocument, "general", "container_image");
  ASSERT_TRUE(image.has_value());
  EXPECT_TRUE(image->is_string);
  EXPECT_EQ(image->text, "imgA");
  const auto managed =
      ReadSettingsValue(kDocument, "general", "manage_runtime_stack");
  ASSERT_TRUE(managed.has_value());
  EXPECT_FALSE(managed->is_string);
  EXPECT_EQ(managed->text, "false");
  const auto port = ReadSettingsValue(kDocument, "network", "magicutor_port");
  ASSERT_TRUE(port.has_value());
  EXPECT_EQ(port->text, "3005");
  EXPECT_FALSE(
      ReadSettingsValue(kDocument, "network", "magician_port").has_value());
  EXPECT_FALSE(ReadSettingsValue(kDocument, "api_keys", "openai").has_value());
  EXPECT_FALSE(
      ReadSettingsValue("[general]\nx = \"a\"\nx = \"b\"\n", "general", "x")
          .has_value());
}

TEST(MagicanSettingsDocument, TomlBasicStringEscapes) {
  EXPECT_EQ(TomlBasicString("/Users/a b/Notes"), "\"/Users/a b/Notes\"");
  EXPECT_EQ(TomlBasicString("q\"b\\n\n\x01"), "\"q\\\"b\\\\n\\n\\u0001\"");
  const std::string document =
      "[general]\nroot = " + TomlBasicString("a\"\\\t\x7f") + "\n";
  const auto value = ReadSettingsValue(document, "general", "root");
  ASSERT_TRUE(value.has_value());
  EXPECT_EQ(value->text, "a\"\\\t\x7f");
}

TEST(MagicanSettingsDocument, EditReplacesAddsAndRemovesFields) {
  constexpr char kDocument[] =
      "# kept\n"
      "[general]\n"
      "manage_runtime_stack = true # managed\n"
      "launch_at_login = false\n"
      "\n"
      "[network]\n"
      "magician_port = 3002\n"
      "engine_base_url = \"https://old.example\"\n"
      "[api_keys]\n"
      "openai = \"secret\"\n";
  const SettingsFieldEdit edits[] = {
      {"general", "manage_runtime_stack", false, "false"},
      {"general", "runtime_root", false, TomlBasicString("/Users/a/Notes")},
      {"network", "engine_base_url", true, ""},
  };
  const auto edited = EditSettingsFields(kDocument, edits);
  ASSERT_TRUE(edited.has_value());
  EXPECT_EQ(*edited,
            "# kept\n"
            "[general]\n"
            "manage_runtime_stack = false # managed\n"
            "launch_at_login = false\n"
            "\n"
            "runtime_root = \"/Users/a/Notes\"\n"
            "[network]\n"
            "magician_port = 3002\n"
            "[api_keys]\n"
            "openai = \"secret\"\n");
}

TEST(MagicanSettingsDocument, EditAddsAMissingSection) {
  const SettingsFieldEdit edits[] = {
      {"network", "engine_base_url", false,
       TomlBasicString("https://engine.example")},
      {"general", "manage_runtime_stack", false, "false"},
  };
  const auto from_nothing = EditSettingsFields("", edits);
  ASSERT_TRUE(from_nothing.has_value());
  EXPECT_EQ(*from_nothing,
            "[network]\nengine_base_url = \"https://engine.example\"\n"
            "[general]\nmanage_runtime_stack = false\n");
  const auto no_newline = EditSettingsFields("[orb]\nhotkey = \"\"", edits);
  ASSERT_TRUE(no_newline.has_value());
  EXPECT_EQ(*no_newline,
            "[orb]\nhotkey = \"\"\n"
            "[network]\nengine_base_url = \"https://engine.example\"\n"
            "[general]\nmanage_runtime_stack = false\n");
  const SettingsFieldEdit remove[] = {{"network", "engine_base_url", true, ""}};
  const auto unchanged = EditSettingsFields("[general]\nx = 1\n", remove);
  ASSERT_TRUE(unchanged.has_value());
  EXPECT_EQ(*unchanged, "[general]\nx = 1\n");
}

TEST(MagicanSettingsDocument, EditReplacesADottedPreambleField) {
  const SettingsFieldEdit edits[] = {
      {"network", "magician_port", false, "3010"}};
  const auto edited =
      EditSettingsFields("network.magician_port = 3002\n", edits);
  ASSERT_TRUE(edited.has_value());
  EXPECT_EQ(*edited, "network.magician_port = 3010\n");
}

TEST(MagicanSettingsDocument, EditRefusesWhatItCannotEditInPlace) {
  const SettingsFieldEdit set_url[] = {
      {"network", "engine_base_url", false, TomlBasicString("https://e.x")}};
  // An inline table, or a dotted preamble key, already defines `network`.
  EXPECT_EQ(
      EditSettingsFields("network = { magician_port = 1 }\n", set_url).error(),
      DocumentError::kMalformed);
  EXPECT_EQ(EditSettingsFields("network.magician_port = 1\n", set_url).error(),
            DocumentError::kMalformed);
  // A field that spans lines.
  const SettingsFieldEdit remove[] = {{"network", "engine_base_url", true, ""}};
  EXPECT_EQ(EditSettingsFields("[network]\nengine_base_url = [\n1]\n", remove)
                .error(),
            DocumentError::kMalformed);
  // The section must be one bare key other than api_keys.
  const SettingsFieldEdit keys[] = {{"api_keys", "openai", false, "\"x\""}};
  EXPECT_EQ(EditSettingsFields("", keys).error(), DocumentError::kMalformed);
  const SettingsFieldEdit dotted[] = {{"a.b", "c", false, "1"}};
  EXPECT_EQ(EditSettingsFields("", dotted).error(), DocumentError::kMalformed);
  // An edit whose value does not parse is refused at the end.
  const SettingsFieldEdit broken[] = {{"general", "x", false, "\"open"}};
  EXPECT_EQ(EditSettingsFields("", broken).error(), DocumentError::kMalformed);
}

// P4-setup-split (C2 swap r1 I-3): a settings "set" never switches the
// LAN opt-in. The socket and Settings pages keep the file's value, in both
// directions; only Run Magician on this Mac changes it.
TEST(MagicanSettingsDocument, ASetKeepsTheLanOptInFromTheFile) {
  // Added by the page: dropped.
  auto added = KeepRunSetupOwnedFields(
      "[network]\nmagician_port = 3002\n",
      "[network]\nmagician_port = 3002\nexpose_lan = true\n");
  ASSERT_TRUE(added.has_value());
  EXPECT_EQ(*added, "[network]\nmagician_port = 3002\n");
  // Left out by the page: kept.
  auto kept = KeepRunSetupOwnedFields("[network]\nexpose_lan = true\n",
                                      "[general]\nprevent_sleep = true\n");
  ASSERT_TRUE(kept.has_value());
  EXPECT_NE(kept->find("expose_lan = true"), std::string::npos);
  // Turned off by the page: still on.
  auto flipped = KeepRunSetupOwnedFields("[network]\nexpose_lan = true\n",
                                         "[network]\nexpose_lan = false\n");
  ASSERT_TRUE(flipped.has_value());
  EXPECT_EQ(*flipped, "[network]\nexpose_lan = true\n");
  // The same value: unchanged, byte for byte.
  EXPECT_EQ(*KeepRunSetupOwnedFields("[network]\nexpose_lan = false\n",
                                     "# note\n[network]\nexpose_lan = false\n"),
            "# note\n[network]\nexpose_lan = false\n");

  // A new data folder while sharing: sharing goes off (C2 re-check N-1).
  auto moved = KeepRunSetupOwnedFields(
      "[general]\nruntime_root = \"/Users/a/Notes\"\n"
      "[network]\nexpose_lan = true\n",
      "[general]\nruntime_root = \"/Volumes/Disk/N\"\n"
      "[network]\nexpose_lan = true\n");
  ASSERT_TRUE(moved.has_value());
  EXPECT_EQ(moved->find("expose_lan"), std::string::npos);
  // The same folder keeps it, and turning it on still is not possible.
  auto same = KeepRunSetupOwnedFields(
      "[general]\nruntime_root = \"/Users/a/Notes\"\n"
      "[network]\nexpose_lan = true\n",
      "[general]\nruntime_root = \"/Users/a/Notes\"\nprevent_sleep = "
      "true\n");
  ASSERT_TRUE(same.has_value());
  EXPECT_NE(same->find("expose_lan = true"), std::string::npos);
  auto moved_off = KeepRunSetupOwnedFields(
      "[general]\nruntime_root = \"/a\"\n",
      "[general]\nruntime_root = \"/b\"\n[network]\nexpose_lan = true\n");
  ASSERT_TRUE(moved_off.has_value());
  EXPECT_EQ(moved_off->find("expose_lan"), std::string::npos);

  // Through the socket's "set".
  const std::string request =
      R"({"op":"set","document":"[network]\nexpose_lan = true\n"})";
  SettingsResponse response = RespondToSettingsRequest(
      "[network]\nmagician_port = 3002\n", request, Installed());
  ASSERT_TRUE(response.write) << response.json;
  EXPECT_EQ(response.document.find("expose_lan"), std::string::npos);
  SettingsResponse off =
      RespondToSettingsRequest("[network]\nexpose_lan = true\n",
                               R"({"op":"set","document":""})", Installed());
  ASSERT_TRUE(off.write) << off.json;
  EXPECT_NE(off.document.find("expose_lan = true"), std::string::npos);
}

TEST(MagicanSettingsDocument, LaunchAtLoginRequiresAnExplicitBoolean) {
  EXPECT_EQ(std::nullopt, ReadLaunchAtLogin(""));
  EXPECT_EQ(std::nullopt,
            ReadLaunchAtLogin("[general]\nprevent_sleep = false\n"));
  EXPECT_EQ(true, ReadLaunchAtLogin("[general]\nlaunch_at_login = true\n"));
  EXPECT_EQ(false, ReadLaunchAtLogin("general = { launch_at_login = false }"));
  EXPECT_EQ(std::nullopt,
            ReadLaunchAtLogin("[general]\nlaunch_at_login = \"true\""));
  EXPECT_EQ(std::nullopt,
            ReadLaunchAtLogin("[[general]]\nlaunch_at_login = false\n"));
}

TEST(MagicanSettingsDocument, RetirementReadoptsOnlyExplicitSavedChoices) {
  EXPECT_FALSE(ShouldReconcileLaunchAtLogin(std::nullopt, false, true));
  EXPECT_FALSE(ShouldReconcileLaunchAtLogin(false, false, false));
  EXPECT_TRUE(ShouldReconcileLaunchAtLogin(false, false, true));
  EXPECT_TRUE(ShouldReconcileLaunchAtLogin(true, true, true));
}

TEST(MagicanSettingsDocument, PreventSleepDefaultsOnLikeDesktop) {
  EXPECT_EQ(true, ReadPreventSleep(""));
  EXPECT_EQ(true, ReadPreventSleep("[general]\nlaunch_at_login = true\n"));
  EXPECT_EQ(true, ReadPreventSleep("[general]\nprevent_sleep = true\n"));
  EXPECT_EQ(false, ReadPreventSleep("[general]\nprevent_sleep = false\n"));
  EXPECT_FALSE(
      ReadPreventSleep("[general]\nprevent_sleep = \"no\"\n").has_value());
  EXPECT_FALSE(ReadPreventSleep("[general\n").has_value());
  // Desktop's serde also takes an inline general table.
  EXPECT_EQ(true, ReadPreventSleep("general = { prevent_sleep = true }\n"));
  EXPECT_EQ(false, ReadPreventSleep("general = { prevent_sleep = false }\n"));
  EXPECT_EQ(false, ReadPreventSleep("general = { launch_at_login = true, "
                                    "prevent_sleep = false }\n"));
  EXPECT_EQ(true, ReadPreventSleep("general = { launch_at_login = true }\n"));
  EXPECT_FALSE(ReadPreventSleep("general = 1\n").has_value());
  EXPECT_FALSE(
      ReadPreventSleep("[[general]]\nprevent_sleep = false\n").has_value());
  EXPECT_FALSE(ReadPreventSleep(
                   "[general]\nprevent_sleep = true\nprevent_sleep = false\n")
                   .has_value());
}

TEST(SettingsDocumentTest, EmptyVoiceDocumentStaysSpeechOnly) {
  const auto empty = ReadVoiceArming("");
  ASSERT_TRUE(empty.has_value());
  EXPECT_EQ(*empty, VoiceArming());
  const auto comments = ReadVoiceArming("# saved later\n");
  ASSERT_TRUE(comments.has_value());
  EXPECT_EQ(*comments, VoiceArming());
}

TEST(SettingsDocumentTest, OrbShortcutRespectsSavedValueAndExplicitClear) {
  const auto defaults = ReadVoiceArming("");
  ASSERT_TRUE(defaults);
  EXPECT_EQ(defaults->orb_shortcut, "Alt+O");
  const auto section = ReadVoiceArming("[orb]\nhotkey = 'Control+O'\n");
  ASSERT_TRUE(section);
  EXPECT_EQ(section->orb_shortcut, "Control+O");
  const auto empty = ReadVoiceArming("orb = { hotkey = '' }\n");
  ASSERT_TRUE(empty);
  EXPECT_TRUE(empty->orb_shortcut.empty());
  const auto invalid = ReadVoiceArming("orb.hotkey = false\n");
  ASSERT_TRUE(invalid);
  EXPECT_TRUE(invalid->orb_shortcut.empty());
  EXPECT_EQ(invalid->duty, "note");
}

TEST(SettingsDocumentTest, VoiceChordsParseFromTheVoiceSection) {
  const auto arming = ReadVoiceArming(
      "[voice]\nvoice_note_shortcut = 'Alt+N'\n"
      "live_ptt_shortcut = 'Control+Shift+P'\n");
  ASSERT_TRUE(arming.has_value());
  EXPECT_EQ(arming->voice_note_shortcut, "Alt+N");
  EXPECT_EQ(arming->live_ptt_shortcut, "Control+Shift+P");
  // Absent keys keep the chords unregistered.
  const auto defaults = ReadVoiceArming("");
  ASSERT_TRUE(defaults);
  EXPECT_FALSE(defaults->voice_note_shortcut.has_value());
  EXPECT_FALSE(defaults->live_ptt_shortcut.has_value());
  // An empty saved value clears the chord; a non-string is malformed.
  const auto cleared = ReadVoiceArming(
      "[voice]\nvoice_note_shortcut = ''\nlive_ptt_shortcut = 5\n");
  ASSERT_TRUE(cleared);
  EXPECT_FALSE(cleared->voice_note_shortcut.has_value());
  EXPECT_FALSE(cleared->live_ptt_shortcut.has_value());
}

TEST(SettingsDocumentTest, SavedDocumentUsesDesktopVoiceDefaults) {
  const auto arming = ReadVoiceArming("[network]\nmagician_port = 3002\n");
  ASSERT_TRUE(arming.has_value());
  EXPECT_EQ(arming->duty, "note");
  EXPECT_TRUE(arming->gesture);
  EXPECT_FALSE(arming->right_option);
  EXPECT_TRUE(arming->wake_phrase.empty());
}

TEST(SettingsDocumentTest, RealtimeAndRightOptionSelectLivePtt) {
  const auto arming = ReadVoiceArming(
      "[general]\nquick_overlay_gesture = 'Double Right Option'\n"
      "[voice]\nvoice_mode = 'realtime'\n");
  ASSERT_TRUE(arming.has_value());
  EXPECT_EQ(arming->duty, "ptt");
  EXPECT_TRUE(arming->gesture);
  EXPECT_TRUE(arming->right_option);
}

TEST(SettingsDocumentTest, DisabledGestureWithWakeArmsThePhraseOnly) {
  const auto arming = ReadVoiceArming(
      "[general]\nquick_overlay_gesture = 'Disabled'\n"
      "[orb]\nwake_enabled = true\n"
      "wake_phrases = ['hey magician', 'yo']\n");
  ASSERT_TRUE(arming.has_value());
  EXPECT_EQ(arming->duty, "wake");
  EXPECT_EQ(arming->wake_phrase, "hey magician");
  EXPECT_FALSE(arming->gesture);
  EXPECT_FALSE(arming->right_option);
}

TEST(SettingsDocumentTest, WakeKeepsTheOptionHoldOnTheSameDuty) {
  const auto arming = ReadVoiceArming(
      "[general]\nquick_overlay_gesture = 'Double Left Option'\n"
      "[voice]\nvoice_mode = 'recording'\n"
      "[orb]\nwake_enabled = true\n");
  ASSERT_TRUE(arming.has_value());
  EXPECT_EQ(arming->duty, "wake");
  EXPECT_EQ(arming->wake_phrase, "hey assistant");
  EXPECT_TRUE(arming->gesture);
  EXPECT_FALSE(arming->right_option);
}

TEST(SettingsDocumentTest, DisabledGestureWithoutWakeStaysSpeechOnly) {
  const auto arming = ReadVoiceArming(
      "[general]\nquick_overlay_gesture = 'none'\n"
      "[voice]\nvoice_mode = 'recording'\n");
  ASSERT_TRUE(arming.has_value());
  EXPECT_EQ(*arming, VoiceArming());
}

TEST(SettingsDocumentTest, UnknownVoiceModeDoesNotArmAHold) {
  const auto arming =
      ReadVoiceArming("[voice]\nvoice_mode = 'carrier pigeon'\n");
  ASSERT_TRUE(arming.has_value());
  EXPECT_TRUE(arming->duty.empty());
  EXPECT_FALSE(arming->gesture);
}

TEST(SettingsDocumentTest, ATooLongWakePhraseDoesNotReplaceTheHold) {
  const std::string phrase(129, 'a');
  const auto arming = ReadVoiceArming(
      "[voice]\nvoice_mode = 'realtime'\n"
      "[orb]\nwake_enabled = true\nwake_phrases = ['" +
      phrase + "']\n");
  ASSERT_TRUE(arming.has_value());
  EXPECT_EQ(arming->duty, "ptt");
  EXPECT_TRUE(arming->wake_phrase.empty());
  EXPECT_TRUE(arming->gesture);
}

TEST(SettingsDocumentTest, VoiceArmingReadsTheSavedComposerChord) {
  const auto absent = ReadVoiceArming("# Existing settings\n");
  ASSERT_TRUE(absent);
  EXPECT_EQ(absent->composer_shortcut, "Alt+Space");

  const auto custom = ReadVoiceArming(
      "[general]\nquick_overlay_shortcut = 'CmdOrCtrl+Shift+Y'\n");
  ASSERT_TRUE(custom);
  EXPECT_EQ(custom->composer_shortcut, "CmdOrCtrl+Shift+Y");

  const auto cleared =
      ReadVoiceArming("general = { quick_overlay_shortcut = '' }\n");
  ASSERT_TRUE(cleared);
  EXPECT_EQ(cleared->composer_shortcut, "");

  const auto invalid =
      ReadVoiceArming("general.quick_overlay_shortcut = false\n");
  ASSERT_TRUE(invalid);
  EXPECT_FALSE(invalid->composer_shortcut.has_value());
}

TEST(SettingsDocumentTest, VoiceArmingRejectsAMalformedDocument) {
  EXPECT_FALSE(ReadVoiceArming("[orb\n").has_value());
  EXPECT_FALSE(ReadVoiceArming("[orb]\nwake_enabled = 1\n").has_value());
  EXPECT_FALSE(ReadVoiceArming("[orb]\nwake_phrases = 'hey'\n").has_value());
  EXPECT_FALSE(ReadVoiceArming("[voice]\nvoice_mode = 'recording'\n"
                                "voice_mode = 'live'\n")
                   .has_value());
  EXPECT_FALSE(ReadVoiceArming("[orb]\narmed_on_battery = 1\n").has_value());
  EXPECT_FALSE(ReadVoiceArming(std::string(kMaxSettingsDocumentBytes + 1, 'a'))
                   .has_value());
}

TEST(SettingsDocumentTest, InlineDisabledGestureStaysSpeechOnly) {
  const auto arming = ReadVoiceArming(
      "general = { quick_overlay_gesture = 'Disabled' }\n");
  ASSERT_TRUE(arming.has_value());
  EXPECT_EQ(*arming, VoiceArming());
}

TEST(SettingsDocumentTest, InlineVoiceAndOrbChoicesAreRead) {
  const auto arming = ReadVoiceArming(
      "general = { quick_overlay_gesture = 'Double Right Option' }\n"
      "voice = { voice_mode = 'realtime' }\n"
      "orb = { wake_enabled = false, armed_on_battery = false }\n");
  ASSERT_TRUE(arming.has_value());
  EXPECT_EQ(arming->duty, "ptt");
  EXPECT_TRUE(arming->gesture);
  EXPECT_TRUE(arming->right_option);
  EXPECT_FALSE(arming->armed_on_battery);
}

TEST(SettingsDocumentTest, InlineWakePhraseIsArmed) {
  const auto arming = ReadVoiceArming(
      "general = { quick_overlay_gesture = 'Disabled' }\n"
      "orb = { wake_enabled = true, wake_phrases = ['hey magician'] }\n");
  ASSERT_TRUE(arming.has_value());
  EXPECT_EQ(arming->duty, "wake");
  EXPECT_EQ(arming->wake_phrase, "hey magician");
  EXPECT_FALSE(arming->gesture);
  EXPECT_TRUE(arming->armed_on_battery);
}

TEST(SettingsDocumentTest, DottedGestureIsTheSameField) {
  const auto arming = ReadVoiceArming(
      "general.quick_overlay_gesture = 'none'\n"
      "voice.voice_mode = 'recording'\n");
  ASSERT_TRUE(arming.has_value());
  EXPECT_EQ(*arming, VoiceArming());
}

TEST(SettingsDocumentTest, UnreadableGestureShapeIsNotArmed) {
  EXPECT_FALSE(
      ReadVoiceArming("[[general]]\nquick_overlay_gesture = 'Disabled'\n")
          .has_value());
  EXPECT_FALSE(ReadVoiceArming("general = 'Disabled'\n").has_value());
  EXPECT_FALSE(ReadVoiceArming("voice = 'realtime'\n").has_value());
  EXPECT_FALSE(ReadVoiceArming("orb = true\n").has_value());
}

TEST(SettingsDocumentTest, WakePowerPolicyIsReadFromTheOrbTable) {
  const auto arming = ReadVoiceArming(
      "[orb]\narmed_on_battery = false\nwake_enabled = true\n");
  ASSERT_TRUE(arming.has_value());
  EXPECT_EQ(arming->duty, "wake");
  EXPECT_FALSE(arming->armed_on_battery);
}

TEST(SettingsDocumentTest, InlineNetworkStillUsesDesktopVoiceDefaults) {
  const auto arming =
      ReadVoiceArming("network = { magician_port = 3002 }\n");
  ASSERT_TRUE(arming.has_value());
  EXPECT_EQ(arming->duty, "note");
  EXPECT_TRUE(arming->gesture);
  EXPECT_FALSE(arming->right_option);
}

TEST(MagicanSettingsDocument, UpdatePreferencesMatchDesktopDefaults) {
  const auto defaults = ReadUpdatePreferences("");
  ASSERT_TRUE(defaults);
  EXPECT_TRUE(defaults->auto_check);
  EXPECT_FALSE(defaults->auto_update_container);

  for (std::string_view document : {
           "[updates]\nauto_check = false\nauto_update_container = true\n",
           "updates = { auto_check = false, auto_update_container = true }\n",
           "updates.auto_check = false\nupdates.auto_update_container = true\n",
       }) {
    const auto preferences = ReadUpdatePreferences(document);
    ASSERT_TRUE(preferences) << document;
    EXPECT_FALSE(preferences->auto_check);
    EXPECT_TRUE(preferences->auto_update_container);
  }
}

TEST(MagicanSettingsDocument, MalformedUpdatePreferencesAreUnresolved) {
  EXPECT_FALSE(ReadUpdatePreferences("[updates]\nauto_check = \"false\"\n"));
  EXPECT_FALSE(ReadUpdatePreferences("updates = false\n"));
  EXPECT_FALSE(ReadUpdatePreferences("[[updates]]\nauto_check = true\n"));
}

TEST(MagicanSettingsDocument, NotificationsUseTheSavedGeneralPreference) {
  EXPECT_EQ(true, ReadNotificationsEnabled(""));
  EXPECT_EQ(false, ReadNotificationsEnabled(
                       "[general]\nnotifications_enabled = false\n"));
  EXPECT_EQ(false, ReadNotificationsEnabled(
                       "general = { notifications_enabled = false }\n"));
  EXPECT_FALSE(ReadNotificationsEnabled(
                   "[general]\nnotifications_enabled = \"false\"\n"));
  EXPECT_FALSE(ReadNotificationsEnabled(
                   "[general]\nnotifications_enabled = true\n"
                   "notifications_enabled = false\n"));
}

TEST(MagicanSettingsDocument, ScreenChordsFollowTheDesktopSettings) {
  const auto defaults = ReadScreenShortcuts("");
  ASSERT_TRUE(defaults);
  EXPECT_EQ(*defaults, (ScreenShortcuts{"shift+alt+s", "shift+alt+a",
                                        "shift+alt+r", "shift+alt+w"}));
  const auto saved = ReadScreenShortcuts(
      "general = { screen_ask_shortcut = '', screen_region_shortcut = 'cmd+a', "
      "screen_clip_shortcut = false }\n");
  ASSERT_TRUE(saved);
  EXPECT_EQ(*saved, (ScreenShortcuts{"", "cmd+a", "", "shift+alt+w"}));
  EXPECT_FALSE(ReadScreenShortcuts("[[general]]\nscreen_watch_shortcut = ''\n"));
}

}  // namespace
}  // namespace magician::settings
