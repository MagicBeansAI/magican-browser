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
                "network.engine_base_url = "https://engine.example"\n"));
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

}  // namespace
}  // namespace magican::settings
