// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/container_api_keys.h"

#include <string>
#include <string_view>
#include <vector>

#include "chrome/browser/magican/runtime/container_api_keys_test_access.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

using Names = std::vector<std::string_view>;

std::string Contents(std::string_view toml) {
  base::expected<ContainerApiKeys, std::string> keys =
      ContainerApiKeysTestAccess::Read(toml);
  EXPECT_TRUE(keys.has_value()) << toml;
  if (!keys.has_value()) {
    return std::string();
  }
  base::expected<std::string, std::string> contents = keys->EnvFileContents();
  EXPECT_TRUE(contents.has_value()) << toml;
  return contents.value_or(std::string());
}

std::string Error(std::string_view toml) {
  base::expected<ContainerApiKeys, std::string> keys =
      ContainerApiKeysTestAccess::Read(toml);
  EXPECT_FALSE(keys.has_value()) << toml;
  return keys.has_value() ? std::string() : keys.error();
}

TEST(MagicanContainerApiKeys, ReadsTheTablesStrings) {
  EXPECT_EQ(Contents("[api_keys]\n"
                     "openai_api_key = \"sk-open\"\n"
                     "anthropic_api_key = 'sk-ant'\n"),
            "OPENAI_API_KEY=sk-open\nANTHROPIC_API_KEY=sk-ant\n");
  base::expected<ContainerApiKeys, std::string> keys =
      ContainerApiKeysTestAccess::Read(
          "[api_keys]\nanthropic_api_key = \"a\"\nopenai_api_key = \"o\"\n");
  ASSERT_TRUE(keys.has_value());
  // The env-file's order, whatever the file's.
  EXPECT_EQ(keys->Names(), (Names{kOpenAiApiKeyEnv, kAnthropicApiKeyEnv}));
}

TEST(MagicanContainerApiKeys, DecodesBasicStringEscapesAndKeepsLiterals) {
  EXPECT_EQ(Contents("[api_keys]\n"
                     "openai_api_key = \"q\\\"b\\\\s\\tt\\u00e9\\U0001F600\"\n"
                     "anthropic_api_key = 'raw\\n\"x\"'\n"),
            "OPENAI_API_KEY=q\"b\\s\tt\xC3\xA9\xF0\x9F\x98\x80\n"
            "ANTHROPIC_API_KEY=raw\\n\"x\"\n");
  // `=` and `#` stay in the value: kvfile cuts at the first `=` only.
  EXPECT_EQ(Contents("[api_keys]\nopenai_api_key = \"a=b#c \"\n"),
            "OPENAI_API_KEY=a=b#c \n");
  // Quoted table and key names, comments and CRLF line ends.
  EXPECT_EQ(Contents("# top\r\n[ \"api_keys\" ] # c\r\n"
                     "\"openai_api_key\" = \"k\" # trailing\r\n"),
            "OPENAI_API_KEY=k\n");
}

TEST(MagicanContainerApiKeys, NoTableOrEmptyValuesAreNoKeys) {
  for (const char* toml :
       {"", "[general]\ncontainer_name = \"m\"\n", "[api_keys]\n",
        "[api_keys]\nopenai_api_key = \"\"\n"
        "anthropic_api_key = ''\n"}) {
    base::expected<ContainerApiKeys, std::string> keys =
        ContainerApiKeysTestAccess::Read(toml);
    ASSERT_TRUE(keys.has_value()) << toml;
    EXPECT_TRUE(keys->empty()) << toml;
    EXPECT_TRUE(keys->Names().empty()) << toml;
    EXPECT_EQ(keys->EnvFileContents(), std::string()) << toml;
  }
}

TEST(MagicanContainerApiKeys, NothingOutsideTheTableIsKept) {
  const std::string contents = Contents(
      "openai_api_key = \"sk-root\"\n"
      "[general]\nopenai_api_key = \"sk-general\"\n"
      "[general.api_keys]\nanthropic_api_key = \"sk-nested\"\n"
      "[network]\nanthropic_api_key = \"sk-net\"\n"
      "[api_keys]\nopenai_api_key = \"sk-real\"\n"
      "gemini_api_key = \"sk-unknown\"\n"
      "[voice]\nanthropic_api_key = \"sk-after\"\n");
  EXPECT_EQ(contents, "OPENAI_API_KEY=sk-real\n");
}

TEST(MagicanContainerApiKeys, AnotherTablesMultiLineValuesAreNotHeaders) {
  base::expected<ContainerApiKeys, std::string> keys =
      ContainerApiKeysTestAccess::Read(
          "[general]\n"
          "note = \"\"\"\n[api_keys]\nopenai_api_key = \"sk-fake\"\n\"\"\"\n"
          "raw = '''\n[api_keys]\n'''\n"
          "list = [\n  \"a\", # c\n  [\"[api_keys]\"],\n]\n"
          "table = { a = 1, b = \"x\" }\n"
          "when = 1979-05-27\n");
  ASSERT_TRUE(keys.has_value());
  EXPECT_TRUE(keys->empty());
}

TEST(MagicanContainerApiKeys, RefusesValuesThatAreNotStrings) {
  for (const char* toml : {
           "[api_keys]\nopenai_api_key = 5\n",
           "[api_keys]\nopenai_api_key = true\n",
           "[api_keys]\nopenai_api_key = [\"sk-array\"]\n",
           "[api_keys]\nopenai_api_key = { v = \"sk-inline\" }\n",
           "[api_keys]\nopenai_api_key = \"\"\"sk-multi\"\"\"\n",
           "[api_keys]\nopenai_api_key = '''sk-multi'''\n",
           // Unknown keys must be strings too.
           "[api_keys]\nother = 1\n",
           // A dotted key would make a sub-table.
           "[api_keys]\nopenai.api_key = \"sk-dotted\"\n",
       }) {
    const std::string error = Error(toml);
    EXPECT_EQ(error,
              "magician.toml's [api_keys] has a value that is not a "
              "single-line string")
        << toml;
    EXPECT_EQ(error.find("sk-"), std::string::npos) << toml;
  }
}

TEST(MagicanContainerApiKeys, RefusesApiKeysThatAreNotAPlainTable) {
  for (const char* toml : {
           "api_keys = { openai_api_key = \"sk-inline\" }\n",
           "api_keys.openai_api_key = \"sk-dotted\"\n",
           "[api_keys.openai]\nkey = \"sk-nested\"\n",
           "[[api_keys]]\nopenai_api_key = \"sk-row\"\n",
       }) {
    EXPECT_EQ(Error(toml),
              "magician.toml's api_keys must be an [api_keys] table of "
              "strings")
        << toml;
  }
}

TEST(MagicanContainerApiKeys, RefusesWhatItCannotRead) {
  for (const char* toml : {
           "[api_keys]\n[api_keys]\n",
           "[api_keys]\nopenai_api_key = \"a\"\nopenai_api_key = \"b\"\n",
           "[api_keys]\nopenai_api_key = \"sk-open\n",
           "[api_keys]\nopenai_api_key = \"sk-\\q\"\n",
           "[api_keys]\nopenai_api_key = \"sk-\\uD800\"\n",
           "[api_keys]\nopenai_api_key = \"sk-raw\x01\"\n",
           "[api_keys]\nopenai_api_key = \"sk-a\" extra\n",
           "[api_keys\nopenai_api_key = \"sk-a\"\n",
           "[general]\nnote = \"\"\"never closed\n",
           "[general]\nlist = [1, 2\n",
       }) {
    const std::string error = Error(toml);
    EXPECT_EQ(error,
              "magician.toml could not be read for the container's API keys")
        << toml;
    EXPECT_EQ(error.find("sk-"), std::string::npos) << toml;
  }
}

TEST(MagicanContainerApiKeys, EnvFileRefusesValuesALineCannotCarry) {
  for (const char* toml : {
           "[api_keys]\nopenai_api_key = \"sk-a\\nB=c\"\n",
           "[api_keys]\nopenai_api_key = \"sk-a\\rb\"\n",
           "[api_keys]\nopenai_api_key = \"sk-a\\fb\"\n",
           "[api_keys]\nopenai_api_key = \"sk-a\\u000Bb\"\n",
           "[api_keys]\nopenai_api_key = \"sk-a\\u0000b\"\n",
           "[api_keys]\nopenai_api_key = \"sk-a\\u0085b\"\n",
           "[api_keys]\nopenai_api_key = \"sk-a\\u2028b\"\n",
           "[api_keys]\nopenai_api_key = \"sk-a\\u2029b\"\n",
           "[api_keys]\nopenai_api_key = 'sk-a\xFF'\n",
       }) {
    base::expected<ContainerApiKeys, std::string> keys =
        ContainerApiKeysTestAccess::Read(toml);
    ASSERT_TRUE(keys.has_value()) << toml;
    const base::expected<std::string, std::string> contents =
        keys->EnvFileContents();
    ASSERT_FALSE(contents.has_value()) << toml;
    EXPECT_NE(contents.error().find("OPENAI_API_KEY"), std::string::npos);
    EXPECT_EQ(contents.error().find("sk-"), std::string::npos) << toml;
  }
  const std::string long_value(kMaxContainerApiKeyBytes + 1, 'k');
  base::expected<ContainerApiKeys, std::string> keys =
      ContainerApiKeysTestAccess::Read("[api_keys]\nanthropic_api_key = \"" +
                                       long_value + "\"\n");
  ASSERT_TRUE(keys.has_value());
  const base::expected<std::string, std::string> contents =
      keys->EnvFileContents();
  ASSERT_FALSE(contents.has_value());
  EXPECT_NE(contents.error().find("ANTHROPIC_API_KEY"), std::string::npos);
  EXPECT_EQ(contents.error().find(long_value), std::string::npos);
}

TEST(MagicanContainerApiKeys, RedactReplacesEverySetValue) {
  base::expected<ContainerApiKeys, std::string> keys =
      ContainerApiKeysTestAccess::Read(
          "[api_keys]\nopenai_api_key = \"sk-open-1\"\n"
          "anthropic_api_key = \"sk-ant-22\"\n");
  ASSERT_TRUE(keys.has_value());
  EXPECT_EQ(keys->Redact("bad sk-open-1 and sk-ant-22, sk-open-1"),
            "bad [redacted] and [redacted], [redacted]");
  EXPECT_EQ(keys->Redact("nothing here"), "nothing here");
  EXPECT_EQ(keys->Redact(""), "");
  ContainerApiKeys none;
  EXPECT_EQ(none.Redact("text"), "text");
}

// Self r1 m1: one value inside, or overlapping, the other never leaves a
// remainder of either, whichever key holds the longer one.
TEST(MagicanContainerApiKeys, RedactLeavesNoPartOfAValueInsideAnother) {
  base::expected<ContainerApiKeys, std::string> inner =
      ContainerApiKeysTestAccess::Read(
          "[api_keys]\nopenai_api_key = \"sk-shared\"\n"
          "anthropic_api_key = \"sk-shared-and-more\"\n");
  ASSERT_TRUE(inner.has_value());
  EXPECT_EQ(inner->Redact("a sk-shared-and-more b sk-shared c"),
            "a [redacted] b [redacted] c");
  base::expected<ContainerApiKeys, std::string> outer =
      ContainerApiKeysTestAccess::Read(
          "[api_keys]\nopenai_api_key = \"sk-shared-and-more\"\n"
          "anthropic_api_key = \"sk-shared\"\n");
  ASSERT_TRUE(outer.has_value());
  EXPECT_EQ(outer->Redact("a sk-shared-and-more b sk-shared c"),
            "a [redacted] b [redacted] c");
  // The end of one is the start of the other.
  base::expected<ContainerApiKeys, std::string> overlap =
      ContainerApiKeysTestAccess::Read(
          "[api_keys]\nopenai_api_key = \"AAAABBBB\"\n"
          "anthropic_api_key = \"BBBBCCCC\"\n");
  ASSERT_TRUE(overlap.has_value());
  EXPECT_EQ(overlap->Redact("x AAAABBBBCCCC y"), "x [redacted] y");
  EXPECT_EQ(overlap->Redact("AAAABBBBAAAABBBB"), "[redacted]");
}

// A value too short to be a provider key withholds a text it occurs in,
// rather than mangling it and showing where it occurs.
TEST(MagicanContainerApiKeys, RedactWithholdsATextHoldingAShortValue) {
  base::expected<ContainerApiKeys, std::string> keys =
      ContainerApiKeysTestAccess::Read(
          "[api_keys]\nopenai_api_key = \"sk-\"\n"
          "anthropic_api_key = \"sk-ant-long-enough\"\n");
  ASSERT_TRUE(keys.has_value());
  EXPECT_EQ(keys->Redact("docker: bad sk- value"), kRedactionWithheld);
  EXPECT_EQ(keys->Redact("no such value here"), "no such value here");
  EXPECT_EQ(keys->Redact("got sk-ant-long-enough"), kRedactionWithheld);
  EXPECT_EQ(std::string(kRedactionWithheld).find("sk-"), std::string::npos);
}

}  // namespace
}  // namespace magican::runtime
