// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/env_file.h"

#include <sys/stat.h>

#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/callback.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/test/bind.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/env_file_internal.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

// Four U+2022 BULLETs in UTF-8.
constexpr char kMask[] = "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2";

// The snapshot entry for `key`, or null.
const base::DictValue* EntryFor(const base::DictValue& snapshot,
                                std::string_view key) {
  const base::ListValue* entries = snapshot.FindList("entries");
  if (!entries) {
    return nullptr;
  }
  for (const base::Value& entry : *entries) {
    const std::string* name = entry.GetDict().FindString("key");
    if (name && *name == key) {
      return &entry.GetDict();
    }
  }
  return nullptr;
}

std::string KeyAt(const base::DictValue& snapshot, size_t index) {
  return *(*snapshot.FindList("entries"))[index].GetDict().FindString("key");
}

// The values dotenvy sets from `content`.
std::map<std::string, std::string> ValuesOf(std::string_view content) {
  return ParseEnvFile(content).values;
}

// env_file.rs:807-813.
TEST(MagicanEnvFile, ParsesQuotesAndExport) {
  const std::map<std::string, std::string> values =
      ValuesOf("export FOO=\"bar baz\"\nPLAIN=abc\n# SKIP=no\n");
  EXPECT_EQ(values.at("FOO"), "bar baz");
  EXPECT_EQ(values.at("PLAIN"), "abc");
  EXPECT_FALSE(values.contains("SKIP"));
}

// X3 s6 r1 I1: the file is read with dotenvy 0.15.7's parser, not Tauri's.
// dotenvy's own cases, parse.rs:282-330 (test_parse_line_env; note the five
// spaces after KEY8=).
TEST(MagicanEnvFile, ReadsLinesAsDotenvyDoes) {
  constexpr std::string_view kBefore = R"env(
KEY=1
KEY2="2"
KEY3='3'
KEY4='fo ur'
KEY5="fi ve"
KEY6=s\ ix
KEY7=
)env";
  // Written apart, so the source has no trailing whitespace.
  constexpr std::string_view kKey8 = "KEY8=     \n";
  constexpr std::string_view kAfter = R"env(KEY9=   # foo
KEY10  ="whitespace before ="
KEY11=    "whitespace after ="
export="export as key"
export   SHELL_LOVER=1
)env";
  const EnvFileRead read = ParseEnvFile(base::StrCat({kBefore, kKey8, kAfter}));
  EXPECT_FALSE(read.stops);
  EXPECT_TRUE(read.skipped.empty());
  EXPECT_TRUE(read.expanded.empty());
  const std::map<std::string, std::string> expected = {
      {"KEY", "1"},
      {"KEY2", "2"},
      {"KEY3", "3"},
      {"KEY4", "fo ur"},
      {"KEY5", "fi ve"},
      {"KEY6", "s ix"},
      {"KEY7", ""},
      {"KEY8", ""},
      {"KEY9", ""},
      {"KEY10", "whitespace before ="},
      {"KEY11", "whitespace after ="},
      {"export", "export as key"},
      {"SHELL_LOVER", "1"},
  };
  EXPECT_EQ(read.values, expected);

  // parse.rs:332-342 (test_parse_line_comment).
  const EnvFileRead comments = ParseEnvFile("\n# foo=bar\n#    ");
  EXPECT_FALSE(comments.stops);
  EXPECT_TRUE(comments.values.empty());
  // parse.rs:485-493 (with_dot): a key may hold a `.` after its first
  // character, which Tauri's key rule refuses.
  EXPECT_EQ(ValuesOf("\n    KEY.Value=VALUE\n    "),
            (std::map<std::string, std::string>{{"KEY.Value", "VALUE"}}));
  // Tauri's parser kept the last assignment; dotenvy sets the first
  // (iter.rs:34-36).
  EXPECT_EQ(ValuesOf("C=first\nC=second\n").at("C"), "first");
  // A key on the first line after a byte order mark is read (iter.rs:58-66).
  EXPECT_EQ(ValuesOf("\xEF\xBB\xBFK=1\n").at("K"), "1");
}

// parse.rs:363-394 (test_parse_value_escapes): dotenvy's escapes, quotes
// and comments, which Tauri's parser read differently.
TEST(MagicanEnvFile, ReadsValuesAsDotenvyDoes) {
  const EnvFileRead read = ParseEnvFile(R"env(
KEY=my\ cool\ value
KEY2=\$sweet
KEY3="awesome stuff \"mang\""
KEY4='sweet $\fgs'\''fds'
KEY5="'\"yay\\"\ "stuff"
KEY6="lol" #well you see when I say lol wh
KEY7="line 1\nline 2"
)env");
  EXPECT_FALSE(read.stops);
  EXPECT_TRUE(read.expanded.empty());
  const std::map<std::string, std::string> expected = {
      {"KEY", "my cool value"},           {"KEY2", "$sweet"},
      {"KEY3", "awesome stuff \"mang\""}, {"KEY4", "sweet $\\fgs'fds"},
      {"KEY5", "'\"yay\\ stuff"},         {"KEY6", "lol"},
      {"KEY7", "line 1\nline 2"},
  };
  EXPECT_EQ(read.values, expected);
  // Where Tauri's parser differed: a comment after a bare value, a single
  // quote that is literal to Tauri, and an escape only Tauri takes.
  EXPECT_EQ(ValuesOf("A=general # the default\n").at("A"), "general");
  EXPECT_EQ(ValuesOf("  A = 'single \\n kept'  \r\n").at("A"),
            "single \\n kept");
  EXPECT_EQ(ValuesOf("D=\nE=\"\"\n"),
            (std::map<std::string, std::string>{{"D", ""}, {"E", ""}}));
}

// Every entry dotenvy fails, each on its own: parse.rs:344-361
// (test_parse_line_invalid), :396-411 (test_parse_value_escapes_invalid),
// :607-652 (a key starting with `.`, an illegal format, an illegal
// escape). Loading stops there. A failed entry's key counts as skipped
// once its `=` is read; a line that never reaches one names no key.
TEST(MagicanEnvFile, EntriesDotenvyFails) {
  for (std::string_view content :
       {"  invalid    \n", "very bacon = yes indeed\n", "=value", ".Key=VALUE",
        "<><><>"}) {
    const EnvFileRead read = ParseEnvFile(content);
    EXPECT_TRUE(read.stops) << content;
    EXPECT_TRUE(read.values.empty()) << content;
    EXPECT_TRUE(read.skipped.empty()) << content;
  }
  for (const auto& [content, key] :
       std::initializer_list<std::pair<std::string_view, std::string_view>>{
           {"KEY=my uncool value\n", "KEY"},
           {"KEY2=\"why\n", "KEY2"},
           {"KEY3='please stop''\n", "KEY3"},
           {"KEY4=h\\8u\n", "KEY4"},
           {"VALUE=>\\f<", "VALUE"},
           {"T=\"a\\tb\"\n", "T"},
           {"R=\"a\\rb\"\n", "R"},
       }) {
    const EnvFileRead read = ParseEnvFile(content);
    EXPECT_TRUE(read.stops) << content;
    EXPECT_TRUE(read.values.empty()) << content;
    EXPECT_EQ(read.skipped, (std::set<std::string>{std::string(key)}))
        << content;
  }
}

// iter.rs:29-40: loading stops at the first entry dotenvy fails, so a key
// assigned after it is skipped, unless an earlier entry set it. parse.rs:
// 575-605 (should_not_parse_unfinished_substitutions) is one such file.
TEST(MagicanEnvFile, LoadingStopsAtTheFirstFailedEntry) {
  EnvFileRead read =
      ParseEnvFile("\n    KEY=VALUE\n    KEY1=>${KEY{<\n    KEY2=2\n");
  EXPECT_TRUE(read.stops);
  EXPECT_EQ(read.values,
            (std::map<std::string, std::string>{{"KEY", "VALUE"}}));
  EXPECT_EQ(read.skipped, (std::set<std::string>{"KEY1", "KEY2"}));

  read = ParseEnvFile("A=1\nB=has space\nC=3\nA=9\n# c\nNOEQUALS\nD=4\n");
  EXPECT_TRUE(read.stops);
  EXPECT_EQ(read.values, (std::map<std::string, std::string>{{"A", "1"}}));
  EXPECT_EQ(read.skipped, (std::set<std::string>{"B", "C", "D"}));

  // A NUL in a value makes the backend's set_var panic: it fails too.
  read = ParseEnvFile(
      base::StrCat({"A=1\nB=x", std::string(1, '\0'), "y\nC=2\n"}));
  EXPECT_TRUE(read.stops);
  EXPECT_EQ(read.values, (std::map<std::string, std::string>{{"A", "1"}}));
  EXPECT_EQ(read.skipped, (std::set<std::string>{"B", "C"}));
}

// parse.rs:414-568 and tests/test-variable-substitution.rs: a `$` outside
// single quotes and not escaped is a substitution, which dotenvy fills
// from the backend's environment. Such a value is marked expanded and its
// substitutions are left out; the rest of it, and whether it loads, follow
// dotenvy.
TEST(MagicanEnvFile, SubstitutionsAreMarkedNotFilled) {
  EnvFileRead read = ParseEnvFile(R"env(
KEY=test
KEY1="${KEY}"
KEY2=">$KEY1<>${KEY2}<"
KEY3=>\$KEY1<>\${KEY2}<
KEY4=">\$KEY1<>\${KEY2}<"
KEY5='>${KEY1}<>$KEY2<'
KEY6=$KEY$KEY
KEY7=">$KEY1_1<>$KEY1}<>$KEY1{<"
KEY8=${KEY1}+KEY_VALUE
STRONG='$ZZZ>>$KEY>>$KEY1>>${KEY}1>>$KEY_U>>${KEY_U}>>\$KEY'
WEAK="$ZZZ>>$KEY>>$KEY1>>${KEY}1>>$KEY_U>>${KEY_U}>>\$KEY"
BARE=$ZZZ>>$KEY>>$KEY1>>${KEY}1>>$KEY_U>>${KEY_U}>>\$KEY
SPACE=$A b
)env");
  EXPECT_FALSE(read.stops);
  EXPECT_EQ(read.expanded,
            (std::set<std::string>{"KEY1", "KEY2", "KEY6", "KEY7", "KEY8",
                                   "WEAK", "BARE", "SPACE"}));
  EXPECT_EQ(read.values.at("KEY"), "test");
  EXPECT_EQ(read.values.at("KEY3"), ">$KEY1<>${KEY2}<");
  EXPECT_EQ(read.values.at("KEY4"), ">$KEY1<>${KEY2}<");
  EXPECT_EQ(read.values.at("KEY5"), ">${KEY1}<>$KEY2<");
  EXPECT_EQ(read.values.at("STRONG"),
            "$ZZZ>>$KEY>>$KEY1>>${KEY}1>>$KEY_U>>${KEY_U}>>\\$KEY");
  // The character that ends a name is taken as text, even a quote: the
  // `"` after `$A` does not close the quote, so the entry fails.
  for (std::string_view content :
       {"K=\"$A\"\n", "K=\"$A\xC3\xA9\"\n", "K=${A\n"}) {
    read = ParseEnvFile(content);
    EXPECT_TRUE(read.stops) << content;
    EXPECT_EQ(read.skipped, (std::set<std::string>{"K"})) << content;
  }
  // Rust's char::is_alphanumeric decides what a name holds: E ACUTE is a
  // letter and runs on in the name above; the EURO SIGN is not, so it ends
  // the name and the `"` closes the quote.
  read = ParseEnvFile("K=\"$A\xE2\x82\xAC\"\nL=\"${A}\"\n");
  EXPECT_FALSE(read.stops);
  EXPECT_EQ(read.expanded, (std::set<std::string>{"K", "L"}));
}

// tests/test-multiline.rs and tests/test-multiline-comment.rs: values over
// several lines, and comments around them.
TEST(MagicanEnvFile, ReadsMultiLineValuesAsDotenvyDoes) {
  // The Rust test's `value`: a real line break, then `\n` and `\"QUOTED\"`
  // as written.
  constexpr std::string_view kValue =
      "-----BEGIN PRIVATE KEY-----\n-----END PRIVATE KEY-----\\n\\\"QUOTED"
      "\\\"";
  const EnvFileRead read = ParseEnvFile(
      base::StrCat({"\nKEY=my\\ cool\\ value\n"
                    "KEY3=\"awesome \\\"stuff\\\"\nmore\non other\nlines\"\n"
                    "KEY4='hello '\\''world'\"\ngood ' \\'morning\"\n"
                    "WEAK=\"",
                    kValue, "\"\nSTRONG='", kValue, "'\n"}));
  EXPECT_FALSE(read.stops);
  EXPECT_EQ(read.values.at("KEY"), "my cool value");
  EXPECT_EQ(read.values.at("KEY3"), "awesome \"stuff\"\nmore\non other\nlines");
  EXPECT_EQ(read.values.at("KEY4"), "hello 'world\ngood ' 'morning");
  EXPECT_EQ(read.values.at("WEAK"),
            "-----BEGIN PRIVATE KEY-----\n-----END PRIVATE KEY-----\n"
            "\"QUOTED\"");
  EXPECT_EQ(read.values.at("STRONG"), kValue);

  const EnvFileRead comments = ParseEnvFile(R"env(
# Start of .env file
# Comment line with single ' quote
# Comment line with double " quote
 # Comment line with double " quote and starts with a space
TESTKEY1=test_val # 1 '" comment
TESTKEY2=test_val_with_#_hash # 2 '" comment
TESTKEY3="test_val quoted with # hash" # 3 '" comment
TESTKEY4="Line 1
# Line 2
Line 3" # 4 Multiline "' comment
TESTKEY5="Line 4
# Line 5
Line 6
" # 5 Multiline "' comment
# End of .env file
)env");
  EXPECT_FALSE(comments.stops);
  const std::map<std::string, std::string> expected = {
      {"TESTKEY1", "test_val"},
      {"TESTKEY2", "test_val_with_#_hash"},
      {"TESTKEY3", "test_val quoted with # hash"},
      {"TESTKEY4", "Line 1\n# Line 2\nLine 3"},
      {"TESTKEY5", "Line 4\n# Line 5\nLine 6\n"},
  };
  EXPECT_EQ(comments.values, expected);
}

// A PEM key pasted with its line breaks, double-quoted: one value to
// dotenvy. Its third line has the form NAME=, which Tauri reads as a key.
constexpr char kPemEntry[] =
    "GITHUB_APP_PRIVATE_KEY=\"-----BEGIN RSA PRIVATE KEY-----\n"
    "MIIEowIBAAKCAQEA\n"
    "Rk9yZXZlcg==\n"
    "-----END RSA PRIVATE KEY-----\"\n";
constexpr char kPemValue[] =
    "-----BEGIN RSA PRIVATE KEY-----\nMIIEowIBAAKCAQEA\nRk9yZXZlcg==\n"
    "-----END RSA PRIVATE KEY-----";

std::string PemFile() {
  return base::StrCat({"A=1\n", kPemEntry, "MAGICIAN_PORT=3002\n"});
}

// The PEM is one entry and one row: no line inside it is a key, and no part
// of it reaches the snapshot, not even as a key or label.
TEST(MagicanEnvFile, AMultiLineValueIsOneEntry) {
  const std::map<std::string, std::string> values = ValuesOf(PemFile());
  EXPECT_EQ(values.size(), 3u);
  EXPECT_EQ(values.at("A"), "1");
  EXPECT_EQ(values.at("GITHUB_APP_PRIVATE_KEY"), kPemValue);
  EXPECT_FALSE(values.contains("Rk9yZXZlcg"));
  EXPECT_EQ(values.at("MAGICIAN_PORT"), "3002");

  const base::DictValue snapshot = EnvSnapshotValue(
      {"production", base::FilePath("/r/.env")}, true, PemFile());
  // The 42 known keys, A and the PEM's key.
  ASSERT_EQ(snapshot.FindList("entries")->size(), 44u);
  EXPECT_FALSE(EntryFor(snapshot, "Rk9yZXZlcg"));
  const base::DictValue* pem = EntryFor(snapshot, "GITHUB_APP_PRIVATE_KEY");
  ASSERT_TRUE(pem);
  EXPECT_EQ(*pem->FindString("value_preview"), kMask);
  const base::DictValue* port = EntryFor(snapshot, "MAGICIAN_PORT");
  ASSERT_TRUE(port);
  EXPECT_EQ(*port->FindString("value_preview"), "3002");
  const std::optional<std::string> json = base::WriteJson(snapshot);
  ASSERT_TRUE(json);
  for (std::string_view part : {"BEGIN", "MIIE", "Rk9y", "END RSA"}) {
    EXPECT_EQ(json->find(part), std::string::npos) << part;
  }
}

// A value over several lines is masked even under a key whose value is
// sent whole: a quote left open by mistake can take in other keys' lines.
TEST(MagicanEnvFile, AMultiLineValueIsMaskedWhateverItsKey) {
  const base::DictValue snapshot =
      EnvSnapshotValue({"production", base::FilePath("/r/.env")}, true,
                       "MEET_BOT_THREAD=\"general\n"
                       "OPENAI_API_KEY=sk-SECRETVALUE\n"
                       "X=\"\n");
  const base::DictValue* thread = EntryFor(snapshot, "MEET_BOT_THREAD");
  ASSERT_TRUE(thread);
  EXPECT_EQ(thread->FindBool("present"), true);
  EXPECT_EQ(thread->FindBool("secret"), true);
  EXPECT_EQ(*thread->FindString("value_preview"), kMask);
  const base::DictValue* openai = EntryFor(snapshot, "OPENAI_API_KEY");
  ASSERT_TRUE(openai);
  EXPECT_EQ(openai->FindBool("present"), false);
  EXPECT_FALSE(EntryFor(snapshot, "X"));
  const std::optional<std::string> json = base::WriteJson(snapshot);
  ASSERT_TRUE(json);
  EXPECT_EQ(json->find("SECRETVALUE"), std::string::npos);
  EXPECT_EQ(json->find("general"), std::string::npos);
}

// dotenvy's quote and escape rules (iter.rs:84-123) decide where an entry
// ends. A `\` escapes the next character inside either quote and outside
// them; a `#` after whitespace, outside quotes, starts a comment; a line
// that is a comment opens no quote; a leading byte order mark is skipped.
TEST(MagicanEnvFile, EntriesEndWhereDotenvySays) {
  const EnvFileRead read = ParseEnvFile(
      // `\"` does not close a double quote: D has three lines.
      "D=\"a\\\"\nX2=2\n\"\n"
      // Outside quotes `\"` opens nothing.
      "E=a\\\"b\nK1=1\n"
      // A comment after whitespace holds no quote.
      "C=1 # it's\nK2=2\n"
      // A `#` right after a value is not a comment: its `'` opens a quote,
      // which the third line closes.
      "H=1#it's\nX3=3\n'\n"
      // A line of whitespace and a `#` is a comment: its `'` opens nothing.
      "  # it's\nK3=3\n"
      // NO-BREAK SPACE is whitespace.
      "N=1\xC2\xA0# it's\nK4=4\n"
      // A `\` at the end of a line escapes its line break only.
      "B=\\\nK5=5\n");
  EXPECT_FALSE(read.stops);
  const std::map<std::string, std::string> expected = {
      {"D", "a\"\nX2=2\n"}, {"E", "a\"b"}, {"C", "1"},  {"H", "1#its\nX3=3\n"},
      {"N", "1"},           {"B", ""},     {"K1", "1"}, {"K2", "2"},
      {"K3", "3"},          {"K4", "4"},   {"K5", "5"},
  };
  EXPECT_EQ(read.values, expected);
  EXPECT_EQ(ValuesOf("\xEF\xBB\xBF# it's\nK=1\n").at("K"), "1");

  // `\'` does not close a single quote either: S has three lines, and no
  // line of it is a key. parse_value then takes the `\` as text and the
  // `'` as the end of the quote, so the last line opens another that never
  // closes, and S fails.
  const EnvFileRead single = ParseEnvFile("S='a\\'\nX1=1\n'\nK=2\n");
  EXPECT_TRUE(single.stops);
  EXPECT_TRUE(single.values.empty());
  EXPECT_EQ(single.skipped, (std::set<std::string>{"S", "K"}));
}

// A quote left open runs to the end of the file. dotenvy fails that entry
// (iter.rs:136-141) and sets nothing of it, so neither its key nor a line
// after it is set. So does a last line without a line break that ends in an
// odd run of `\` or of whitespace. The snapshot lists the open entry's key
// as one that does not load, and no line inside it.
TEST(MagicanEnvFile, AnOpenQuoteRunsToTheEnd) {
  constexpr char kOpen[] = "A=1\nU=\"open\nB=2\n# c\n";
  std::map<std::string, std::string> values = ValuesOf(kOpen);
  EXPECT_EQ(values.size(), 1u);
  EXPECT_EQ(values.at("A"), "1");
  const base::DictValue snapshot =
      EnvSnapshotValue({"production", base::FilePath("/r/.env")}, true, kOpen);
  // The 42 known keys, A and U.
  EXPECT_EQ(snapshot.FindList("entries")->size(), 44u);
  const base::DictValue* open = EntryFor(snapshot, "U");
  ASSERT_TRUE(open);
  EXPECT_EQ(open->FindBool("loads"), false);
  EXPECT_EQ(*open->FindString("value_preview"), kWontLoadPreview);
  EXPECT_FALSE(EntryFor(snapshot, "B"));
  EXPECT_EQ(snapshot.FindBool("loads"), false);
  for (std::string_view content :
       {"A=1\nB='x", "A=1\nB='x\n", "A=1\nB=2\\", "A=1\nB=2 "}) {
    const EnvFileRead read = ParseEnvFile(content);
    EXPECT_EQ(read.values.size(), 1u) << content;
    EXPECT_FALSE(read.values.contains("B")) << content;
    EXPECT_TRUE(read.stops) << content;
    EXPECT_TRUE(read.skipped.contains("B")) << content;
  }
  // Two spaces, or a line break, end it. A `\` before the line break
  // escapes it, and parse_value then ends on an escape, which it allows.
  EXPECT_EQ(ValuesOf("A=1\nB=2  ").at("B"), "2");
  EXPECT_EQ(ValuesOf("A=1\nB=2\\\n").at("B"), "2");

  // The editor replaces or removes only the open entry's first line, and
  // keeps the lines its quote swallowed. It keeps the entry byte for byte
  // for an edit of another key.
  EXPECT_EQ(UpdateEnvContent(kOpen, "U", "x"), "A=1\nU=x\nB=2\n# c\n");
  EXPECT_EQ(UpdateEnvContent(kOpen, "U", std::nullopt), "A=1\nB=2\n# c\n");
  EXPECT_EQ(UpdateEnvContent(kOpen, "A", "9"), "A=9\nU=\"open\nB=2\n# c\n");
}

// X3 x3fix-eacces r1 m6: lines an open quote swallowed may hold keys the
// user typed or pasted. A save or removal of the open entry's key keeps
// them, and they load again; only that entry's first line changes.
TEST(MagicanEnvFile, UpdateKeepsTheLinesAnOpenQuoteSwallowed) {
  constexpr char kOpen[] =
      "A=1\nU=\"stray\nOPENAI_API_KEY=sk-pasted\n# note\n\nB='two words'\n";
  constexpr char kSwallowed[] =
      "OPENAI_API_KEY=sk-pasted\n# note\n\nB='two words'\n";
  EXPECT_FALSE(ValuesOf(kOpen).contains("OPENAI_API_KEY"));

  std::string next = UpdateEnvContent(kOpen, "U", "x");
  EXPECT_EQ(next, base::StrCat({"A=1\nU=x\n", kSwallowed}));
  std::map<std::string, std::string> values = ValuesOf(next);
  EXPECT_EQ(values.size(), 4u);
  EXPECT_EQ(values.at("U"), "x");
  EXPECT_EQ(values.at("OPENAI_API_KEY"), "sk-pasted");
  EXPECT_EQ(values.at("B"), "two words");

  next = UpdateEnvContent(kOpen, "U", std::nullopt);
  EXPECT_EQ(next, base::StrCat({"A=1\n", kSwallowed}));
  values = ValuesOf(next);
  EXPECT_EQ(values.size(), 3u);
  EXPECT_FALSE(values.contains("U"));
  EXPECT_EQ(values.at("OPENAI_API_KEY"), "sk-pasted");

  // A swallowed entry of the same key goes, as a later duplicate does, and
  // so does the first line of one that leaves a quote open again.
  EXPECT_EQ(UpdateEnvContent("U=\"a\nU=b\nC=3\n", "U", "x"), "U=x\nC=3\n");
  EXPECT_EQ(UpdateEnvContent("U=\"a\nU='b\nC=3\n", "U", "x"), "U=x\nC=3\n");
  EXPECT_EQ(UpdateEnvContent("U=\"a\nU='b\nC=3\n", "U", std::nullopt), "C=3\n");
  // A swallowed line that opens another key's quote keeps the rest inside
  // it, as dotenvy reads it.
  EXPECT_EQ(UpdateEnvContent("U=\"a\nD='b\nC=3\n", "U", "x"),
            "U=x\nD='b\nC=3\n");
  // An open entry of one line goes whole.
  EXPECT_EQ(UpdateEnvContent("A=1\nU=\"a", "U", "x"), "A=1\nU=x\n");
}

// The editor replaces or removes a multi-line entry as a whole, and keeps
// it byte for byte for an edit of any other key; the file still reads.
TEST(MagicanEnvFile, UpdateKeepsAMultiLineEntryWhole) {
  EXPECT_EQ(UpdateEnvContent(PemFile(), "GITHUB_APP_PRIVATE_KEY", "new"),
            "A=1\nGITHUB_APP_PRIVATE_KEY=new\nMAGICIAN_PORT=3002\n");
  EXPECT_EQ(UpdateEnvContent(PemFile(), "GITHUB_APP_PRIVATE_KEY", std::nullopt),
            "A=1\nMAGICIAN_PORT=3002\n");

  std::string next = UpdateEnvContent(PemFile(), "MAGICIAN_PORT", "1");
  EXPECT_EQ(next, base::StrCat({"A=1\n", kPemEntry, "MAGICIAN_PORT=1\n"}));
  EXPECT_EQ(ValuesOf(next).at("GITHUB_APP_PRIVATE_KEY"), kPemValue);
  next = UpdateEnvContent(PemFile(), "A", std::nullopt);
  EXPECT_EQ(next, base::StrCat({kPemEntry, "MAGICIAN_PORT=3002\n"}));
  EXPECT_EQ(ValuesOf(next).at("GITHUB_APP_PRIVATE_KEY"), kPemValue);
  next = UpdateEnvContent(PemFile(), "NEW", "v");
  EXPECT_EQ(next,
            base::StrCat({PemFile(), "\n# Added by Magican Desktop\nNEW=v\n"}));
  std::map<std::string, std::string> values = ValuesOf(next);
  EXPECT_EQ(values.size(), 4u);
  EXPECT_EQ(values.at("GITHUB_APP_PRIVATE_KEY"), kPemValue);
  EXPECT_EQ(values.at("NEW"), "v");

  // The line that looks like a key is not one: a save of its name is a new
  // key, and the PEM stays whole.
  next = UpdateEnvContent(PemFile(), "Rk9yZXZlcg", "x");
  EXPECT_EQ(next,
            base::StrCat(
                {PemFile(), "\n# Added by Magican Desktop\nRk9yZXZlcg=x\n"}));
  values = ValuesOf(next);
  EXPECT_EQ(values.at("GITHUB_APP_PRIVATE_KEY"), kPemValue);
  EXPECT_EQ(values.at("Rk9yZXZlcg"), "x");
}

// env_file.rs:815-819.
TEST(MagicanEnvFile, UpdateReplacesAndRemovesDuplicates) {
  EXPECT_EQ(UpdateEnvContent("FOO=old\nBAR=1\nFOO=older\n", "FOO", "new value"),
            "FOO=\"new value\"\nBAR=1\n");
}

// env_file.rs:821-825.
TEST(MagicanEnvFile, UpdateAppendsANewKeyWithTheMarker) {
  EXPECT_EQ(UpdateEnvContent("FOO=1\n", "BAR", "2"),
            "FOO=1\n\n# Added by Magican Desktop\nBAR=2\n");
  // The marker is written once.
  EXPECT_EQ(UpdateEnvContent("FOO=1\n\n# Added by Magican Desktop\nBAR=2\n",
                             "BAZ", "3"),
            "FOO=1\n\n# Added by Magican Desktop\nBAR=2\n\nBAZ=3\n");
  EXPECT_EQ(UpdateEnvContent("", "A", "1"),
            "# Added by Magican Desktop\nA=1\n");
}

// env_file.rs:827-831.
TEST(MagicanEnvFile, UpdateDeletesAKey) {
  EXPECT_EQ(UpdateEnvContent("FOO=1\nBAR=2\n", "FOO", std::nullopt), "BAR=2\n");
  EXPECT_EQ(UpdateEnvContent("FOO=1\n", "FOO", std::nullopt), "");
  EXPECT_EQ(UpdateEnvContent("FOO=1\n", "OTHER", std::nullopt), "FOO=1\n");
}

TEST(MagicanEnvFile, UpdateKeepsCommentsAndDropsCarriageReturns) {
  EXPECT_EQ(UpdateEnvContent("# c\r\nexport FOO=1\r\nX=2", "FOO", ""),
            "# c\nFOO=\nX=2\n");
}

TEST(MagicanEnvFile, RenderedValuesReadBack) {
  // Every value a save takes reads back through dotenvy's parser as given.
  // (Tauri's `\r` and `\t` escapes are not dotenvy's; a save refuses those
  // characters, SaveArgumentsRefuseControlCharacters.)
  for (std::string_view value :
       {"plain-value_1.2/3:4@5%6+7=8,9", "two words", "q\"uote", "back\\slash",
        "#hash", "it's", "a = b # c", "\xC3\xA9 \xC2\xA0", " lead", "trail "}) {
    const std::string content = UpdateEnvContent("", "K", value);
    const EnvFileRead read = ParseEnvFile(content);
    EXPECT_FALSE(read.stops) << content;
    EXPECT_FALSE(read.expanded.contains("K")) << content;
    EXPECT_EQ(read.values.at("K"), value) << content;
  }
  EXPECT_EQ(UpdateEnvContent("", "K", "a,b"),
            "# Added by Magican Desktop\nK=a,b\n");
  EXPECT_EQ(UpdateEnvContent("", "K", "a b"),
            "# Added by Magican Desktop\nK=\"a b\"\n");
}

// A value with a `$` and no `'` is single-quoted, which dotenvy reads as
// is; Tauri's double quotes would have dotenvy expand `$NAME`. A save
// refuses a value with both (SaveArgumentsRefuseWhatDotenvyCannotReadBack).
TEST(MagicanEnvFile, DollarValuesAreSingleQuoted) {
  EXPECT_EQ(UpdateEnvContent("", "K", "pa$$word"),
            "# Added by Magican Desktop\nK='pa$$word'\n");
  EXPECT_EQ(UpdateEnvContent("", "K", "${HOME} \"x\" \\n #y"),
            "# Added by Magican Desktop\nK='${HOME} \"x\" \\n #y'\n");
  // An even run of `\` at the end leaves the closing `'` unescaped.
  EXPECT_EQ(UpdateEnvContent("", "K", "pa$s\\\\"),
            "# Added by Magican Desktop\nK='pa$s\\\\'\n");
  // Without a `$`, Tauri's rendering.
  EXPECT_EQ(UpdateEnvContent("", "K", "it's"),
            "# Added by Magican Desktop\nK=\"it's\"\n");
  for (std::string_view value : {"pa$$word", "${HOME} \"x\" \\n #y",
                                 " $lead and trail$ ", "$", "pa$s\\\\"}) {
    const std::string content = UpdateEnvContent("", "K", value);
    const EnvFileRead read = ParseEnvFile(content);
    EXPECT_EQ(read.values.at("K"), value) << content;
    EXPECT_FALSE(read.expanded.contains("K")) << content;
  }
}

TEST(MagicanEnvFile, KeysAreTauris) {
  EXPECT_TRUE(IsValidEnvKey("_A1"));
  EXPECT_TRUE(IsValidEnvKey("openai_api_key"));
  EXPECT_FALSE(IsValidEnvKey(""));
  EXPECT_FALSE(IsValidEnvKey("1A"));
  EXPECT_FALSE(IsValidEnvKey("A-B"));
  EXPECT_FALSE(IsValidEnvKey("A B"));
  EXPECT_FALSE(IsValidEnvKey("A=B"));
}

// Only the table's non-secret keys are sent whole. Every other key is
// secret, whatever its name: Tauri's name guess would send the second group
// whole.
TEST(MagicanEnvFile, SecretKeyNames) {
  for (std::string_view key :
       {"OPENAI_API_KEY", "MAGICIAN_OWNER_TELEGRAM_IDENTITIES", "MY_KEY",
        "api_token", "CLIENT_SECRET", "DB_PASSWORD", "AAA"}) {
    EXPECT_TRUE(IsSecretEnvKey(key)) << key;
  }
  for (std::string_view key :
       {"CF_ACCESS_CLIENT_ID", "KAPSO_WEBHOOK_URL", "MAGICIAN_UI_ACCESS_EMAILS",
        "KAPSO_PHONE_NUMBER", "MAGICIAN_OWNER_KAPSO_IDENTITIES", "DATABASE_URL",
        "REDIS_DSN", "magician_port"}) {
    EXPECT_TRUE(IsSecretEnvKey(key)) << key;
  }
  for (std::string_view key : {"MAGICIAN_PORT", "MAGICIAN_MINIMAX_GROUP_ID",
                               "MAGICIAN_HOST_GATEWAY_URL", "MEET_BOT_STT",
                               "MAGICIAN_VOSK_MODEL_DIR"}) {
    EXPECT_FALSE(IsSecretEnvKey(key)) << key;
  }
}

// The server setup's keys (C1, 2 Dec 16:40), and no key of Tauri's table.
TEST(MagicanEnvFile, ServerSetupKeys) {
  for (std::string_view key :
       {"CLOUDFLARE_API_TOKEN", "CLOUDFLARE_ACCOUNT_ID",
        "CLOUDFLARE_PAGES_API_TOKEN", "CLOUDFLARED_TOKEN",
        "CF_ACCESS_CLIENT_ID", "CF_ACCESS_CLIENT_SECRET", "CF_ACCESS",
        "CF_API_TOKEN", "CF_ACCOUNT_ID", "cf_account_id",
        "MAGICIAN_CF_ACCOUNT_ID", "MAGICIAN_CF_ACCESS_AUD",
        "MAGICIAN_TUNNEL_MODE", "MAGICIAN_TUNNEL_ZONE",
        "MAGICIAN_CONNECT_REMOTE_URL", "MAGICIAN_CONNECT_HOST",
        "cloudflare_api_token", "Cf_Access_Client_Secret"}) {
    EXPECT_TRUE(IsServerSetupEnvKey(key)) << key;
  }
  for (std::string_view key :
       {"CLOUDFLARE", "CLOUDFLAREX", "CF", "CFX_TOKEN", "MY_CF_TOKEN",
        "MY_CLOUDFLARE_TOKEN", "MAGICIAN_CONFIG_PATH", "MAGICIAN_CONNECTOR",
        "OPENAI_API_KEY"}) {
    EXPECT_FALSE(IsServerSetupEnvKey(key)) << key;
  }
  const base::DictValue snapshot =
      EnvSnapshotValue({"production", base::FilePath("/r/.env")}, false, "");
  ASSERT_EQ(snapshot.FindList("entries")->size(), 42u);
  for (const base::Value& entry : *snapshot.FindList("entries")) {
    EXPECT_FALSE(IsServerSetupEnvKey(*entry.GetDict().FindString("key")));
  }
}

// The six tunnel and connect host keys with no common prefix
// (P4-setup-split, C1 3 Dec 00:10) are exact names, ASCII case ignored.
TEST(MagicanEnvFile, ServerSetupExactKeys) {
  for (std::string_view key :
       {"MAGICIAN_IOS_HOST", "MAGICIAN_WEBHOOK_HOST", "MAGICIAN_UI_HOST",
        "MAGICIAN_MOBILE_PUBLIC_ORIGIN", "MAGICIAN_UI_ACCESS_EMAILS",
        "MAGICIAN_ENABLE_FUNNEL", "magician_ios_host",
        "Magician_Enable_Funnel"}) {
    EXPECT_TRUE(IsServerSetupEnvKey(key)) << key;
  }
  // Neither a longer name, a shorter one, nor a sibling of the same family.
  for (std::string_view key :
       {"MAGICIAN_UI_HOSTNAME", "MAGICIAN_UI_HOST_", "MAGICIAN_UI_HOS",
        "MAGICIAN_UI_PORT", "MAGICIAN_UI_URL", "MAGICIAN_IOS_HOSTS",
        "MAGICIAN_WEBHOOK_HOST_URL", "MAGICIAN_MOBILE_PUBLIC_ORIGINS",
        "MAGICIAN_ENABLE_FUNNEL_X", "MAGICIAN_ENABLE", "MY_MAGICIAN_UI_HOST",
        "MAGICIAN_UI_ACCESS_EMAIL"}) {
    EXPECT_FALSE(IsServerSetupEnvKey(key)) << key;
  }
}

// A save of one of the six is refused, set or removed.
TEST(MagicanEnvFile, SaveArgumentsRefuseServerSetupExactKeys) {
  for (std::string_view key :
       {"MAGICIAN_IOS_HOST", "MAGICIAN_WEBHOOK_HOST", "MAGICIAN_UI_HOST",
        "MAGICIAN_MOBILE_PUBLIC_ORIGIN", "MAGICIAN_UI_ACCESS_EMAILS",
        "MAGICIAN_ENABLE_FUNNEL", "magician_ui_host"}) {
    const base::Value set(base::DictValue().Set(
        "request", base::DictValue().Set("key", key).Set("value", "x")));
    EXPECT_FALSE(ParseSaveEnvironmentValueArgs(&set)) << key;
    const base::Value remove(base::DictValue().Set(
        "request",
        base::DictValue().Set("key", key).Set("value", base::Value())));
    EXPECT_FALSE(ParseSaveEnvironmentValueArgs(&remove)) << key;
  }
  // A longer name is an ordinary key.
  const base::Value longer(base::DictValue().Set(
      "request",
      base::DictValue().Set("key", "MAGICIAN_UI_HOSTNAME").Set("value", "x")));
  EXPECT_TRUE(ParseSaveEnvironmentValueArgs(&longer));
}

// The snapshot gives the six no row, so neither their names nor their
// values reach the page.
TEST(MagicanEnvFile, SnapshotLeavesOutServerSetupExactKeys) {
  const base::DictValue snapshot =
      EnvSnapshotValue({"production", base::FilePath("/r/.env")}, true,
                       "MAGICIAN_IOS_HOST=hostvalue1\n"
                       "MAGICIAN_WEBHOOK_HOST=hostvalue2\n"
                       "MAGICIAN_UI_HOST=hostvalue3\n"
                       "MAGICIAN_MOBILE_PUBLIC_ORIGIN=hostvalue4\n"
                       "MAGICIAN_UI_ACCESS_EMAILS=hostvalue5\n"
                       "export MAGICIAN_ENABLE_FUNNEL=\"hostvalue6\"\n"
                       "MAGICIAN_UI_HOSTNAME=kept\n");
  const std::optional<std::string> json = base::WriteJson(snapshot);
  ASSERT_TRUE(json);
  EXPECT_EQ(json->find("hostvalue"), std::string::npos);
  EXPECT_EQ(json->find("FUNNEL"), std::string::npos);
  EXPECT_EQ(json->find("IOS_HOST"), std::string::npos);
  EXPECT_EQ(json->find("ACCESS_EMAILS"), std::string::npos);
  EXPECT_EQ(json->find("MOBILE_PUBLIC_ORIGIN"), std::string::npos);
  EXPECT_FALSE(EntryFor(snapshot, "MAGICIAN_UI_HOST"));
  EXPECT_TRUE(EntryFor(snapshot, "MAGICIAN_UI_HOSTNAME"));
}

// The snapshot has no row for a server setup key, so neither its name nor
// any part of its value reaches the page.
TEST(MagicanEnvFile, SnapshotLeavesOutServerSetupKeys) {
  const base::DictValue snapshot =
      EnvSnapshotValue({"production", base::FilePath("/r/.env")}, true,
                       "CLOUDFLARE_API_TOKEN=cfvalue1\n"
                       "CLOUDFLARED_TOKEN=cfvalue2\n"
                       "CF_ACCESS_CLIENT_ID=cfvalue3\n"
                       "CF_ACCESS_CLIENT_SECRET=cfvalue4\n"
                       "MAGICIAN_CF_ACCOUNT_ID=cfvalue5\n"
                       "MAGICIAN_TUNNEL_MODE=cfvalue6\n"
                       "export MAGICIAN_CONNECT_REMOTE_URL=\"cfvalue7\"\n"
                       "cloudflare_api_token=cfvalue8\n"
                       "CF_API_TOKEN=cfvalue9\n"
                       "CF_ACCOUNT_ID=cfvalue10\n"
                       "OPENAI_API_KEY=sk-1\n");
  // The 42 known keys only.
  ASSERT_EQ(snapshot.FindList("entries")->size(), 42u);
  EXPECT_TRUE(EntryFor(snapshot, "OPENAI_API_KEY"));
  EXPECT_FALSE(EntryFor(snapshot, "CLOUDFLARE_API_TOKEN"));
  const std::optional<std::string> json = base::WriteJson(snapshot);
  ASSERT_TRUE(json);
  EXPECT_EQ(json->find("cfvalue"), std::string::npos);
  EXPECT_EQ(json->find("CLOUDFLARE"), std::string::npos);
  EXPECT_EQ(json->find("cloudflare"), std::string::npos);
  EXPECT_EQ(json->find("CF_"), std::string::npos);
  EXPECT_EQ(json->find("TUNNEL"), std::string::npos);
  EXPECT_EQ(json->find("CONNECT"), std::string::npos);
}

TEST(MagicanEnvFile, PreviewsMaskSecrets) {
  EXPECT_EQ(ValuePreview("", true, false), "Not set");
  EXPECT_EQ(ValuePreview("", true, true), "Empty");
  EXPECT_EQ(ValuePreview("3002", false, true), "3002");
  // A secret is the mask alone, whatever its size: no suffix, no length.
  // Tauri would send "efgh", and a short secret whole.
  for (std::string_view value :
       {"sk-abcdefgh", "abc", "x", "x\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9",
        "a-much-longer-secret-value-of-forty-characters"}) {
    EXPECT_EQ(ValuePreview(value, true, true), kMask) << value;
  }
}

TEST(MagicanEnvFile, SnapshotListsKnownKeysThenTheRest) {
  const ActiveEnvFile file{"production", base::FilePath("/r/.env")};
  const base::DictValue snapshot = EnvSnapshotValue(
      file, true,
      "OPENAI_API_KEY=sk-123456789\nZED_TOKEN=tok-abcdef\nAAA=plain\n"
      "MAGICIAN_PORT=3002\nANTHROPIC_API_KEY=\n");
  EXPECT_EQ(*snapshot.FindString("mode"), "production");
  EXPECT_EQ(*snapshot.FindString("path"), "/r/.env");
  EXPECT_EQ(snapshot.FindBool("exists"), true);
  EXPECT_EQ(snapshot.FindBool("restart_required"), true);
  EXPECT_EQ(snapshot.FindBool("loads"), true);
  EXPECT_TRUE(snapshot.Find("load_warning")->is_none());
  const base::ListValue& entries = *snapshot.FindList("entries");
  // 41 known keys and the two unknown ones.
  ASSERT_EQ(entries.size(), 43u);
  for (const base::Value& entry : entries) {
    EXPECT_EQ(entry.GetDict().FindBool("loads"), true);
  }
  EXPECT_EQ(KeyAt(snapshot, 0), "OPENAI_API_KEY");
  EXPECT_EQ(KeyAt(snapshot, 1), "ANTHROPIC_API_KEY");
  EXPECT_EQ(KeyAt(snapshot, 40), "MAGICIAN_VOSK_MODEL_DIR");
  EXPECT_EQ(KeyAt(snapshot, 41), "AAA");
  EXPECT_EQ(KeyAt(snapshot, 42), "ZED_TOKEN");
  EXPECT_FALSE(EntryFor(snapshot, "MAGICIAN_OWNER_KAPSO_IDENTITIES"));

  const base::DictValue* openai = EntryFor(snapshot, "OPENAI_API_KEY");
  ASSERT_TRUE(openai);
  EXPECT_EQ(*openai->FindString("label"), "OpenAI API Key");
  EXPECT_EQ(*openai->FindString("category"), "Provider Keys");
  EXPECT_EQ(openai->FindBool("known"), true);
  EXPECT_EQ(openai->FindBool("secret"), true);
  EXPECT_EQ(openai->FindBool("present"), true);
  EXPECT_EQ(openai->FindBool("empty"), false);
  EXPECT_EQ(*openai->FindString("value_preview"), kMask);
  EXPECT_EQ(*openai->FindString("config_path"),
            "llm.router.profiles.*.api_key_env");
  EXPECT_EQ(openai->FindBool("requires_restart"), true);

  const base::DictValue* anthropic = EntryFor(snapshot, "ANTHROPIC_API_KEY");
  ASSERT_TRUE(anthropic);
  EXPECT_EQ(anthropic->FindBool("empty"), true);
  EXPECT_EQ(*anthropic->FindString("value_preview"), "Empty");

  const base::DictValue* port = EntryFor(snapshot, "MAGICIAN_PORT");
  ASSERT_TRUE(port);
  EXPECT_EQ(*port->FindString("value_preview"), "3002");

  const base::DictValue* gemini = EntryFor(snapshot, "GEMINI_API_KEY");
  ASSERT_TRUE(gemini);
  EXPECT_EQ(gemini->FindBool("present"), false);
  EXPECT_EQ(*gemini->FindString("value_preview"), "Not set");

  const base::DictValue* token = EntryFor(snapshot, "ZED_TOKEN");
  ASSERT_TRUE(token);
  EXPECT_EQ(token->FindBool("known"), false);
  EXPECT_EQ(token->FindBool("secret"), true);
  EXPECT_EQ(*token->FindString("label"), "ZED_TOKEN");
  EXPECT_EQ(*token->FindString("category"), "Advanced");
  EXPECT_EQ(*token->FindString("description"), "Custom environment variable.");
  EXPECT_EQ(*token->FindString("value_preview"), kMask);
  EXPECT_TRUE(token->Find("config_path")->is_none());

  // An unknown key is masked, though its name does not look secret.
  const base::DictValue* plain = EntryFor(snapshot, "AAA");
  ASSERT_TRUE(plain);
  EXPECT_EQ(plain->FindBool("known"), false);
  EXPECT_EQ(plain->FindBool("secret"), true);
  EXPECT_EQ(*plain->FindString("value_preview"), kMask);
}

// No preview anywhere in the snapshot holds any part of a secret value: a
// secret that is set and not empty is the mask alone.
TEST(MagicanEnvFile, SnapshotNeverHoldsASecretWhole) {
  const base::DictValue snapshot = EnvSnapshotValue(
      {"production", base::FilePath("/r/.env")}, true,
      "OPENAI_API_KEY=sk-SECRETVALUE1\nZED_TOKEN=tok-SECRETVALUE2\n"
      "MAGICIAN_OWNER_TELEGRAM_IDENTITIES=SECRETVALUE3\n");
  for (const base::Value& entry : *snapshot.FindList("entries")) {
    const std::string& preview = *entry.GetDict().FindString("value_preview");
    EXPECT_EQ(preview.find("SECRETVALUE"), std::string::npos) << preview;
    if (entry.GetDict().FindBool("secret") == true &&
        entry.GetDict().FindBool("present") == true) {
      EXPECT_EQ(preview, kMask);
    }
  }
}

// X3 s6 r1 I1: every key assigned at or after the entry dotenvy stops at,
// and not set before it, is marked as not loading, with a fixed preview
// and no part of its value; the file says so with a fixed text. A key set
// before the stop loads, even if the file assigns it again after.
TEST(MagicanEnvFile, SnapshotMarksWhatWontLoad) {
  const base::DictValue snapshot =
      EnvSnapshotValue({"production", base::FilePath("/r/.env")}, true,
                       "MAGICIAN_PORT=3002\n"
                       "MEET_BOT_THREAD=SECRETVALUE0 x\n"
                       "OPENAI_API_KEY=sk-SECRETVALUE1\n"
                       "MAGICIAN_PORT=SECRETVALUE4\n"
                       "ZED_TOKEN=\"SECRETVALUE2\n");
  EXPECT_EQ(snapshot.FindBool("loads"), false);
  EXPECT_EQ(*snapshot.FindString("load_warning"), kEnvFileStopsText);
  // The 42 known keys and ZED_TOKEN.
  EXPECT_EQ(snapshot.FindList("entries")->size(), 43u);
  const base::DictValue* port = EntryFor(snapshot, "MAGICIAN_PORT");
  ASSERT_TRUE(port);
  EXPECT_EQ(port->FindBool("loads"), true);
  EXPECT_EQ(*port->FindString("value_preview"), "3002");
  for (std::string_view key :
       {"MEET_BOT_THREAD", "OPENAI_API_KEY", "ZED_TOKEN"}) {
    const base::DictValue* entry = EntryFor(snapshot, key);
    ASSERT_TRUE(entry) << key;
    EXPECT_EQ(entry->FindBool("loads"), false) << key;
    EXPECT_EQ(entry->FindBool("present"), true) << key;
    EXPECT_EQ(entry->FindBool("empty"), false) << key;
    EXPECT_EQ(entry->FindBool("secret"), true) << key;
    EXPECT_EQ(*entry->FindString("value_preview"), "Won't load") << key;
  }
  const base::DictValue* gemini = EntryFor(snapshot, "GEMINI_API_KEY");
  ASSERT_TRUE(gemini);
  EXPECT_EQ(gemini->FindBool("present"), false);
  EXPECT_EQ(gemini->FindBool("loads"), true);
  const std::optional<std::string> json = base::WriteJson(snapshot);
  ASSERT_TRUE(json);
  EXPECT_EQ(json->find("SECRETVALUE"), std::string::npos);
  EXPECT_EQ(std::string_view(kEnvFileStopsText),
            std::string_view("Magican stops reading this file at a line it "
                             "can't parse, so the values marked as not "
                             "loading are skipped. Fix that line, then "
                             "restart."));
}

// A value dotenvy fills from the backend's environment is masked whatever
// its key: its text depends on that environment, and the file's own may be
// another key's secret.
TEST(MagicanEnvFile, SnapshotMasksASubstitution) {
  const base::DictValue snapshot = EnvSnapshotValue(
      {"production", base::FilePath("/r/.env")}, true,
      "OPENAI_API_KEY=sk-SECRETVALUE1\nMEET_BOT_THREAD=x$OPENAI_API_KEY\n"
      "MEET_BOT_STT='$literal'\n");
  const base::DictValue* thread = EntryFor(snapshot, "MEET_BOT_THREAD");
  ASSERT_TRUE(thread);
  EXPECT_EQ(thread->FindBool("secret"), true);
  EXPECT_EQ(thread->FindBool("loads"), true);
  EXPECT_EQ(*thread->FindString("value_preview"), kMask);
  const base::DictValue* stt = EntryFor(snapshot, "MEET_BOT_STT");
  ASSERT_TRUE(stt);
  EXPECT_EQ(stt->FindBool("secret"), false);
  EXPECT_EQ(*stt->FindString("value_preview"), "$literal");
}

TEST(MagicanEnvFile, SaveArgumentsAreTheRequest) {
  const base::Value save(base::DictValue().Set(
      "request", base::DictValue().Set("key", "FOO").Set("value", "bar")));
  std::optional<EnvValueEdit> edit = ParseSaveEnvironmentValueArgs(&save);
  ASSERT_TRUE(edit);
  EXPECT_EQ(edit->key, "FOO");
  EXPECT_EQ(edit->value, "bar");

  const base::Value remove(base::DictValue().Set(
      "request",
      base::DictValue().Set("key", "FOO").Set("value", base::Value())));
  edit = ParseSaveEnvironmentValueArgs(&remove);
  ASSERT_TRUE(edit);
  EXPECT_FALSE(edit->value);

  const base::Value absent(
      base::DictValue().Set("request", base::DictValue().Set("key", "FOO")));
  edit = ParseSaveEnvironmentValueArgs(&absent);
  ASSERT_TRUE(edit);
  EXPECT_FALSE(edit->value);

  EXPECT_FALSE(ParseSaveEnvironmentValueArgs(nullptr));
  const base::Value bad_key(base::DictValue().Set(
      "request", base::DictValue().Set("key", "1FOO").Set("value", "x")));
  EXPECT_FALSE(ParseSaveEnvironmentValueArgs(&bad_key));
  const base::Value number(base::DictValue().Set(
      "request", base::DictValue().Set("key", "FOO").Set("value", 1)));
  EXPECT_FALSE(ParseSaveEnvironmentValueArgs(&number));
  const base::Value extra(base::DictValue().Set(
      "request",
      base::DictValue().Set("key", "FOO").Set("value", "x").Set("more", 1)));
  EXPECT_FALSE(ParseSaveEnvironmentValueArgs(&extra));
  const base::Value outer(
      base::DictValue()
          .Set("request", base::DictValue().Set("key", "FOO"))
          .Set("more", 1));
  EXPECT_FALSE(ParseSaveEnvironmentValueArgs(&outer));
  const base::Value bare(base::DictValue().Set("key", "FOO"));
  EXPECT_FALSE(ParseSaveEnvironmentValueArgs(&bare));
}

// X3 s6 r1 I2: a save may carry the snapshot's "version", 64 lowercase hex
// digits. Without one it is the save the current page sends.
TEST(MagicanEnvFile, SaveArgumentsTakeAnOptionalVersion) {
  const std::string version =
      base::StrCat({"0123456789abcdef", std::string(48, 'f')});
  const auto save = [](base::Value version_value) {
    return base::Value(base::DictValue().Set(
        "request", base::DictValue()
                       .Set("key", "FOO")
                       .Set("value", "bar")
                       .Set("version", std::move(version_value))));
  };
  base::Value args = save(base::Value(version));
  std::optional<EnvValueEdit> edit = ParseSaveEnvironmentValueArgs(&args);
  ASSERT_TRUE(edit);
  EXPECT_EQ(edit->version, version);
  EXPECT_EQ(edit->value, "bar");
  const base::Value remove(base::DictValue().Set(
      "request", base::DictValue().Set("key", "FOO").Set("version", version)));
  edit = ParseSaveEnvironmentValueArgs(&remove);
  ASSERT_TRUE(edit);
  EXPECT_FALSE(edit->value);
  EXPECT_EQ(edit->version, version);
  std::vector<base::Value> bad;
  bad.emplace_back(std::string(63, 'a'));
  bad.emplace_back(std::string(65, 'a'));
  bad.emplace_back(std::string(64, 'A'));
  bad.emplace_back(std::string(64, 'g'));
  bad.emplace_back(1);
  bad.emplace_back();
  for (const base::Value& value : bad) {
    args = save(value.Clone());
    EXPECT_FALSE(ParseSaveEnvironmentValueArgs(&args)) << value;
  }
  const base::Value without(base::DictValue().Set(
      "request", base::DictValue().Set("key", "FOO").Set("value", "bar")));
  edit = ParseSaveEnvironmentValueArgs(&without);
  ASSERT_TRUE(edit);
  EXPECT_FALSE(edit->version);
}

// The snapshot's "version" follows the file's text, and nothing else: equal
// for the same text, different for other text, and a missing file is not
// an empty one.
TEST(MagicanEnvFile, SnapshotVersionFollowsTheText) {
  const auto version_of = [](bool exists, std::string_view content) {
    return *EnvSnapshotValue({"production", base::FilePath("/r/.env")}, exists,
                             content)
                .FindString("version");
  };
  const std::string version = version_of(true, "A=1\n");
  EXPECT_EQ(version.size(), 64u);
  EXPECT_EQ(version.find_first_not_of("0123456789abcdef"), std::string::npos);
  EXPECT_EQ(version_of(true, "A=1\n"), version);
  EXPECT_EQ(
      *EnvSnapshotValue({"override", base::FilePath("/o.env")}, true, "A=1\n")
           .FindString("version"),
      version);
  EXPECT_NE(version_of(true, "A=2\n"), version);
  EXPECT_NE(version_of(true, ""), version_of(false, ""));
}

// A value of up to kMaxEnvValueBytes is taken; a longer one is refused.
TEST(MagicanEnvFile, SaveArgumentsCapTheValue) {
  const auto save = [](std::string value) {
    return base::Value(base::DictValue().Set(
        "request",
        base::DictValue().Set("key", "FOO").Set("value", std::move(value))));
  };
  const base::Value largest = save(std::string(kMaxEnvValueBytes, 'a'));
  std::optional<EnvValueEdit> edit = ParseSaveEnvironmentValueArgs(&largest);
  ASSERT_TRUE(edit);
  EXPECT_EQ(edit->value->size(), kMaxEnvValueBytes);
  const base::Value over = save(std::string(kMaxEnvValueBytes + 1, 'a'));
  EXPECT_FALSE(ParseSaveEnvironmentValueArgs(&over));
}

// A value with a control character is refused: TAB, CR, LF, NUL, any other
// byte below 0x20, and DEL. Other bytes pass.
TEST(MagicanEnvFile, SaveArgumentsRefuseControlCharacters) {
  const auto save = [](std::string value) {
    return base::Value(base::DictValue().Set(
        "request",
        base::DictValue().Set("key", "FOO").Set("value", std::move(value))));
  };
  for (const std::string& value :
       {std::string("a\tb"), std::string("a\rb"), std::string("a\nb"),
        std::string("a\0b", 3), std::string(1, '\0'), std::string("\x01"),
        std::string("\x1b[31m"), std::string("\x1f"), std::string("a\x7f")}) {
    const base::Value args = save(value);
    EXPECT_FALSE(ParseSaveEnvironmentValueArgs(&args)) << value.size();
  }
  for (const std::string& value :
       {std::string("a b"), std::string("~"), std::string("\xC3\xA9"),
        std::string("pa$$word"), std::string("it's \"q\" \\")}) {
    const base::Value args = save(value);
    std::optional<EnvValueEdit> edit = ParseSaveEnvironmentValueArgs(&args);
    ASSERT_TRUE(edit) << value;
    EXPECT_EQ(edit->value, value);
  }
}

// A value with a `$` and a `'`, or with a `$` and an odd run of `\` at its
// end, is refused before the click: dotenvy would expand the first or leave
// its quote open, and would read past the second's closing `'`. An even
// run, a `\` elsewhere, or no `$` passes.
TEST(MagicanEnvFile, SaveArgumentsRefuseWhatDotenvyCannotReadBack) {
  const auto save = [](std::string_view value) {
    return base::Value(base::DictValue().Set(
        "request", base::DictValue().Set("key", "FOO").Set("value", value)));
  };
  for (std::string_view value :
       {"it's $5", "$'", "'$", "pa$s\\", "$x\\\\\\", "\\$\\"}) {
    const base::Value args = save(value);
    EXPECT_FALSE(ParseSaveEnvironmentValueArgs(&args)) << value;
  }
  for (std::string_view value :
       {"it's", "it's\\", "a\\", "pa$s\\\\", "$\\x", "$", "\\$"}) {
    const base::Value args = save(value);
    std::optional<EnvValueEdit> edit = ParseSaveEnvironmentValueArgs(&args);
    ASSERT_TRUE(edit) << value;
    EXPECT_EQ(edit->value, std::string(value));
  }
}

// A server setup key is neither set nor removed, whatever the case.
TEST(MagicanEnvFile, SaveArgumentsRefuseServerSetupKeys) {
  for (std::string_view key :
       {"CLOUDFLARE_API_TOKEN", "CLOUDFLARED_TOKEN", "CF_ACCESS_CLIENT_SECRET",
        "MAGICIAN_CF_ACCOUNT_ID", "MAGICIAN_TUNNEL_MODE",
        "MAGICIAN_CONNECT_REMOTE_URL", "cloudflare_api_token", "CF_API_TOKEN",
        "cf_account_id"}) {
    const base::Value set(base::DictValue().Set(
        "request", base::DictValue().Set("key", key).Set("value", "x")));
    EXPECT_FALSE(ParseSaveEnvironmentValueArgs(&set)) << key;
    const base::Value remove(base::DictValue().Set(
        "request",
        base::DictValue().Set("key", key).Set("value", base::Value())));
    EXPECT_FALSE(ParseSaveEnvironmentValueArgs(&remove)) << key;
    const base::Value absent(
        base::DictValue().Set("request", base::DictValue().Set("key", key)));
    EXPECT_FALSE(ParseSaveEnvironmentValueArgs(&absent)) << key;
  }
}

struct FakeEnv {
  std::map<std::string, std::string, std::less<>> vars;
  std::optional<std::string> Get(std::string_view key) const {
    const auto found = vars.find(key);
    if (found == vars.end()) {
      return std::nullopt;
    }
    return found->second;
  }
};

base::expected<ActiveEnvFile, std::string> Resolve(
    const FakeEnv& env,
    const RuntimeConfig& config) {
  return ResolveEnvFile([&env](std::string_view key) { return env.Get(key); },
                        config, base::FilePath("/Users/u"));
}

TEST(MagicanEnvFile, ResolvesTheActiveFile) {
  RuntimeConfig config;
  FakeEnv env;
  base::expected<ActiveEnvFile, std::string> file = Resolve(env, config);
  ASSERT_TRUE(file.has_value());
  EXPECT_EQ(file->mode, "production");
  EXPECT_EQ(file->path.value(), "/Users/u/MagicianNotes/.env");

  env.vars["MAGICIAN_ROOT_DIR"] = "/root";
  env.vars["TAURI_DEBUG"] = "";
  file = Resolve(env, config);
  ASSERT_TRUE(file.has_value());
  EXPECT_EQ(file->mode, "development");
  EXPECT_EQ(file->path.value(), "/root/.env.development");

  env.vars[kEnvFileOverrideVar] = "  /elsewhere/custom.env ";
  file = Resolve(env, config);
  ASSERT_TRUE(file.has_value());
  EXPECT_EQ(file->mode, "override");
  EXPECT_EQ(file->path.value(), "/elsewhere/custom.env");

  // A blank override is no override.
  env.vars[kEnvFileOverrideVar] = "  ";
  file = Resolve(env, config);
  ASSERT_TRUE(file.has_value());
  EXPECT_EQ(file->mode, "development");
}

TEST(MagicanEnvFile, ARemoteEngineIsRefusedUnlessOverridden) {
  RuntimeConfig config;
  config.engine_base_url = "https://engine.example.com";
  FakeEnv env;
  EXPECT_EQ(Resolve(env, config),
            base::unexpected(std::string(kEngineOwnedEnvFileText)));
  env.vars[kEnvFileOverrideVar] = "/elsewhere/custom.env";
  EXPECT_TRUE(Resolve(env, config).has_value());
}

class MagicanEnvFileDiskTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(dir_.CreateUniqueTempDir());
    file_ = {"production", dir_.GetPath().Append("root").Append(".env")};
  }

  base::ScopedTempDir dir_;
  ActiveEnvFile file_;
};

TEST_F(MagicanEnvFileDiskTest, AMissingFileReadsEmpty) {
  base::expected<base::DictValue, std::string> snapshot =
      ReadEnvSnapshot(file_);
  ASSERT_TRUE(snapshot.has_value());
  EXPECT_EQ(snapshot->FindBool("exists"), false);
  EXPECT_EQ(snapshot->FindList("entries")->size(), 42u);
}

TEST_F(MagicanEnvFileDiskTest, TextThatIsNotUtf8IsRefused) {
  ASSERT_TRUE(base::CreateDirectory(file_.path.DirName()));
  ASSERT_TRUE(base::WriteFile(file_.path, "A=\xFF\n"));
  EXPECT_FALSE(ReadEnvSnapshot(file_).has_value());
}

std::string ErrorOf(
    const base::expected<base::DictValue, std::string>& result) {
  return result.has_value() ? "(no error)" : result.error();
}

// Only a regular file is read. A FIFO is never opened, so neither the
// snapshot nor a save waits for a writer; a link is not followed, even to
// a good file; a folder is refused. A save of any of them changes nothing.
TEST_F(MagicanEnvFileDiskTest, OnlyARegularFileIsRead) {
  EnvValueEdit edit;
  edit.key = "FOO";
  edit.value = "1";
  const auto at = [this](std::string_view name) {
    const base::FilePath folder = dir_.GetPath().Append(name);
    EXPECT_TRUE(base::CreateDirectory(folder));
    return ActiveEnvFile{"production", folder.Append(".env")};
  };
  const auto refused = [](const ActiveEnvFile& file) {
    return base::StrCat(
        {"failed to read ", file.path.value(), ": not a regular file"});
  };

  const ActiveEnvFile fifo = at("fifo");
  ASSERT_EQ(mkfifo(fifo.path.value().c_str(), 0600), 0);
  EXPECT_EQ(ErrorOf(ReadEnvSnapshot(fifo)), refused(fifo));
  EXPECT_EQ(ErrorOf(SaveEnvValue(fifo, edit)), refused(fifo));
  struct stat info = {};
  ASSERT_EQ(lstat(fifo.path.value().c_str(), &info), 0);
  EXPECT_TRUE(S_ISFIFO(info.st_mode));

  const base::FilePath target = dir_.GetPath().Append("target.env");
  ASSERT_TRUE(base::WriteFile(target, "FOO=0\n"));
  const ActiveEnvFile linked = at("linked");
  ASSERT_TRUE(base::CreateSymbolicLink(target, linked.path));
  EXPECT_EQ(ErrorOf(ReadEnvSnapshot(linked)), refused(linked));
  EXPECT_EQ(ErrorOf(SaveEnvValue(linked, edit)), refused(linked));
  EXPECT_TRUE(base::IsLink(linked.path));
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(target, &written));
  EXPECT_EQ(written, "FOO=0\n");

  // A dangling link is not a missing file.
  const ActiveEnvFile dangling = at("dangling");
  ASSERT_TRUE(base::CreateSymbolicLink(dir_.GetPath().Append("missing.env"),
                                       dangling.path));
  EXPECT_EQ(ErrorOf(ReadEnvSnapshot(dangling)), refused(dangling));
  EXPECT_EQ(ErrorOf(SaveEnvValue(dangling, edit)), refused(dangling));
  EXPECT_FALSE(base::PathExists(dir_.GetPath().Append("missing.env")));

  const ActiveEnvFile folder = at("folder");
  ASSERT_TRUE(base::CreateDirectory(folder.path));
  EXPECT_EQ(ErrorOf(ReadEnvSnapshot(folder)), refused(folder));
  EXPECT_EQ(ErrorOf(SaveEnvValue(folder, edit)), refused(folder));
}

TEST_F(MagicanEnvFileDiskTest, SaveCreatesTheFileAndAnswersTheSnapshot) {
  EnvValueEdit edit;
  edit.key = "OPENAI_API_KEY";
  edit.value = "sk-new-secret-value";
  base::expected<base::DictValue, std::string> snapshot =
      SaveEnvValue(file_, edit);
  ASSERT_TRUE(snapshot.has_value()) << snapshot.error();
  EXPECT_EQ(snapshot->FindBool("exists"), true);
  const base::DictValue* entry = EntryFor(*snapshot, "OPENAI_API_KEY");
  ASSERT_TRUE(entry);
  EXPECT_EQ(*entry->FindString("value_preview"), kMask);
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written,
            "# Added by Magican Desktop\nOPENAI_API_KEY=sk-new-secret-value\n");
  // A new file is the writer's, readable by its user only.
  int mode = 0;
  ASSERT_TRUE(base::GetPosixFilePermissions(file_.path, &mode));
  EXPECT_EQ(mode, 0600);
}

TEST_F(MagicanEnvFileDiskTest, SaveKeepsAnExistingFilesPermissions) {
  ASSERT_TRUE(base::CreateDirectory(file_.path.DirName()));
  ASSERT_TRUE(base::WriteFile(file_.path, "# keep\nFOO=1\nBAR=2\n"));
  ASSERT_TRUE(base::SetPosixFilePermissions(file_.path, 0644));
  EnvValueEdit edit;
  edit.key = "FOO";
  ASSERT_TRUE(SaveEnvValue(file_, edit).has_value());
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, "# keep\nBAR=2\n");
  int mode = 0;
  ASSERT_TRUE(base::GetPosixFilePermissions(file_.path, &mode));
  EXPECT_EQ(mode, 0644);
}

// A save that would make the file larger than the editor reads (1 MiB) is
// refused and writes nothing; one that stays within it is written.
TEST_F(MagicanEnvFileDiskTest, SaveNeverWritesAFileTooLargeToRead) {
  constexpr size_t kMaxFileBytes = 1024 * 1024;
  const std::string content =
      base::StrCat({std::string(kMaxFileBytes - 10, '#'), "\n"});
  ASSERT_TRUE(base::CreateDirectory(file_.path.DirName()));
  ASSERT_TRUE(base::WriteFile(file_.path, content));
  EnvValueEdit edit;
  edit.key = "FOO";
  edit.value = "0123456789";
  base::expected<base::DictValue, std::string> refused =
      SaveEnvValue(file_, edit);
  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(
      refused.error(),
      base::StrCat({"failed to replace ", file_.path.value(), ": over 1 MiB"}));
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, content);
  // Removing a key that is not there writes the same bytes, which fit.
  edit.value = std::nullopt;
  EXPECT_TRUE(SaveEnvValue(file_, edit).has_value());
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, content);
}

// Editing another key keeps every server setup line byte for byte, and the
// answer leaves them out. An edit of one is refused and changes nothing.
TEST_F(MagicanEnvFileDiskTest, SaveKeepsServerSetupLines) {
  constexpr std::string_view kTunnel =
      "# tunnel\n"
      "CLOUDFLARE_API_TOKEN=cf-token-value\n"
      "export  CF_ACCESS_CLIENT_SECRET = \"a b\\\\c\" \n"
      "MAGICIAN_TUNNEL_MODE='quick $x'\n"
      "\tCLOUDFLARED_TOKEN=eyJ.x.y\n";
  ASSERT_TRUE(base::CreateDirectory(file_.path.DirName()));
  ASSERT_TRUE(base::WriteFile(file_.path, base::StrCat({kTunnel,
                                                        "OPENAI_API_KEY=old\n"
                                                        "MAGICIAN_PORT=1\n"})));
  EnvValueEdit edit;
  edit.key = "OPENAI_API_KEY";
  edit.value = "new";
  base::expected<base::DictValue, std::string> snapshot =
      SaveEnvValue(file_, edit);
  ASSERT_TRUE(snapshot.has_value()) << snapshot.error();
  EXPECT_EQ(snapshot->FindList("entries")->size(), 42u);
  EXPECT_FALSE(EntryFor(*snapshot, "CLOUDFLARE_API_TOKEN"));
  edit.key = "MAGICIAN_PORT";
  edit.value = std::nullopt;
  ASSERT_TRUE(SaveEnvValue(file_, edit).has_value());
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  const std::string expected = base::StrCat({kTunnel, "OPENAI_API_KEY=new\n"});
  EXPECT_EQ(written, expected);

  edit.key = "CLOUDFLARE_API_TOKEN";
  edit.value = "replaced";
  base::expected<base::DictValue, std::string> refused =
      SaveEnvValue(file_, edit);
  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(refused.error(), "This key cannot be edited here.");
  edit.value = std::nullopt;
  EXPECT_FALSE(SaveEnvValue(file_, edit).has_value());
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, expected);
}

// SaveEnvValue checks the value as the arguments do, for an edit built any
// other way, and writes nothing for one it refuses.
TEST_F(MagicanEnvFileDiskTest, SaveRefusesAValueTheArgumentsRefuse) {
  constexpr std::string_view kContent = "FOO=1\n";
  ASSERT_TRUE(base::CreateDirectory(file_.path.DirName()));
  ASSERT_TRUE(base::WriteFile(file_.path, kContent));
  EnvValueEdit edit;
  edit.key = "FOO";
  for (const std::string& value :
       {std::string(kMaxEnvValueBytes + 1, 'a'), std::string("a\nb"),
        std::string("a\0b", 3), std::string("a\x7f"), std::string("it's $5"),
        std::string("pa$s\\")}) {
    edit.value = value;
    EXPECT_EQ(ErrorOf(SaveEnvValue(file_, edit)),
              "This value cannot be saved here.")
        << value.size();
  }
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, kContent);
  edit.value = std::string(kMaxEnvValueBytes, 'a');
  EXPECT_TRUE(SaveEnvValue(file_, edit).has_value());
}

// On disk: a save of another key keeps the PEM byte for byte, and its answer
// holds no part of it; a save of the PEM's key takes every line of it.
TEST_F(MagicanEnvFileDiskTest, SaveKeepsAMultiLineValueWhole) {
  ASSERT_TRUE(base::CreateDirectory(file_.path.DirName()));
  ASSERT_TRUE(base::WriteFile(file_.path, PemFile()));
  EnvValueEdit edit;
  edit.key = "MAGICIAN_PORT";
  edit.value = "1";
  base::expected<base::DictValue, std::string> snapshot =
      SaveEnvValue(file_, edit);
  ASSERT_TRUE(snapshot.has_value()) << snapshot.error();
  EXPECT_EQ(snapshot->FindList("entries")->size(), 44u);
  const std::optional<std::string> json = base::WriteJson(*snapshot);
  ASSERT_TRUE(json);
  EXPECT_EQ(json->find("Rk9y"), std::string::npos);
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, base::StrCat({"A=1\n", kPemEntry, "MAGICIAN_PORT=1\n"}));

  edit.key = "GITHUB_APP_PRIVATE_KEY";
  edit.value = std::nullopt;
  ASSERT_TRUE(SaveEnvValue(file_, edit).has_value());
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, "A=1\nMAGICIAN_PORT=1\n");
}

// A key appended after a quote left open to the end of the file would be
// part of that entry, which dotenvy fails: the save is refused and writes
// nothing. A save before the open entry, or of its own key, is written; the
// latter keeps the lines the quote swallowed, which then load.
TEST_F(MagicanEnvFileDiskTest, SaveRefusesAValueAnOpenQuoteWouldTakeIn) {
  constexpr std::string_view kOpen = "A=1\nU=\"open\nB=2\n";
  ASSERT_TRUE(base::CreateDirectory(file_.path.DirName()));
  ASSERT_TRUE(base::WriteFile(file_.path, kOpen));
  EnvValueEdit edit;
  edit.key = "NEW";
  edit.value = "v";
  EXPECT_EQ(ErrorOf(SaveEnvValue(file_, edit)), kEnvSaveWontLoadText);
  edit.key = "B";
  EXPECT_EQ(ErrorOf(SaveEnvValue(file_, edit)), kEnvSaveWontLoadText);
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, kOpen);

  edit.key = "A";
  edit.value = "9";
  ASSERT_TRUE(SaveEnvValue(file_, edit).has_value());
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, "A=9\nU=\"open\nB=2\n");
  edit.key = "U";
  edit.value = "x";
  ASSERT_TRUE(SaveEnvValue(file_, edit).has_value());
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, "A=9\nU=x\nB=2\n");
  edit.key = "B";
  edit.value = "3";
  ASSERT_TRUE(SaveEnvValue(file_, edit).has_value());
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, "A=9\nU=x\nB=3\n");
}

// X3 x3fix-eacces r1 m6, on disk: a save of the open entry's key keeps a
// key the quote swallowed, which then loads, and the answer masks it.
TEST_F(MagicanEnvFileDiskTest, SaveOfAnOpenEntryKeepsTheKeysItSwallowed) {
  constexpr std::string_view kOpen =
      "A=1\nMEET_BOT_THREAD=\"stray\nOPENAI_API_KEY=sk-pasted-value\nB=2\n";
  ASSERT_TRUE(base::CreateDirectory(file_.path.DirName()));
  ASSERT_TRUE(base::WriteFile(file_.path, kOpen));
  EnvValueEdit edit;
  edit.key = "MEET_BOT_THREAD";
  edit.value = "x";
  base::expected<base::DictValue, std::string> snapshot =
      SaveEnvValue(file_, edit);
  ASSERT_TRUE(snapshot.has_value()) << snapshot.error();
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written,
            "A=1\nMEET_BOT_THREAD=x\nOPENAI_API_KEY=sk-pasted-value\nB=2\n");
  EXPECT_EQ(snapshot->FindBool("loads"), true);
  const base::DictValue* key = EntryFor(*snapshot, "OPENAI_API_KEY");
  ASSERT_TRUE(key);
  EXPECT_EQ(key->FindBool("loads"), true);
  EXPECT_EQ(*key->FindString("value_preview"), kMask);
  const std::optional<std::string> json = base::WriteJson(*snapshot);
  ASSERT_TRUE(json);
  EXPECT_EQ(json->find("sk-pasted"), std::string::npos);

  edit.value = std::nullopt;
  ASSERT_TRUE(SaveEnvValue(file_, edit).has_value());
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, "A=1\nOPENAI_API_KEY=sk-pasted-value\nB=2\n");
}

// X3 s6 r1 I1: an earlier entry dotenvy fails (here an unquoted space)
// stops the backend before any later value. A save of a key after it, in
// place or appended, is refused with a fixed text and writes nothing. A save
// before it, a removal, and a save that fixes the failed entry itself are
// written.
TEST_F(MagicanEnvFileDiskTest, SaveRefusesAValueTheBackendWouldSkip) {
  constexpr std::string_view kBroken = "A=1\nMEET_BOT_THREAD=two words\nB=2\n";
  ASSERT_TRUE(base::CreateDirectory(file_.path.DirName()));
  ASSERT_TRUE(base::WriteFile(file_.path, kBroken));
  EnvValueEdit edit;
  for (std::string_view key : {"B", "NEW"}) {
    edit.key = std::string(key);
    edit.value = "3";
    EXPECT_EQ(ErrorOf(SaveEnvValue(file_, edit)), kEnvSaveWontLoadText) << key;
  }
  EXPECT_EQ(std::string_view(kEnvSaveWontLoadText),
            std::string_view("Nothing was saved: Magican stops reading the "
                             "environment file at an earlier line, so it "
                             "would skip this value. Fix that line first."));
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, kBroken);

  edit.key = "A";
  edit.value = "9";
  base::expected<base::DictValue, std::string> snapshot =
      SaveEnvValue(file_, edit);
  ASSERT_TRUE(snapshot.has_value()) << snapshot.error();
  EXPECT_EQ(snapshot->FindBool("loads"), false);
  const base::DictValue* b = EntryFor(*snapshot, "B");
  ASSERT_TRUE(b);
  EXPECT_EQ(b->FindBool("loads"), false);

  // Fixing the failed entry: it is replaced in place, quoted, and every
  // later entry loads again.
  edit.key = "MEET_BOT_THREAD";
  edit.value = "two words";
  snapshot = SaveEnvValue(file_, edit);
  ASSERT_TRUE(snapshot.has_value()) << snapshot.error();
  EXPECT_EQ(snapshot->FindBool("loads"), true);
  EXPECT_TRUE(snapshot->Find("load_warning")->is_none());
  b = EntryFor(*snapshot, "B");
  ASSERT_TRUE(b);
  EXPECT_EQ(b->FindBool("loads"), true);
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, "A=9\nMEET_BOT_THREAD=\"two words\"\nB=2\n");

  // A removal sets nothing, so it is never refused for an earlier entry.
  ASSERT_TRUE(base::WriteFile(file_.path, kBroken));
  edit.key = "B";
  edit.value = std::nullopt;
  ASSERT_TRUE(SaveEnvValue(file_, edit).has_value());
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, "A=1\nMEET_BOT_THREAD=two words\n");
}

// The names in `folder`, files and folders.
std::vector<std::string> NamesIn(const base::FilePath& folder) {
  std::vector<std::string> names;
  base::FileEnumerator files(
      folder, /*recursive=*/false,
      base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = files.Next(); !path.empty(); path = files.Next()) {
    names.push_back(path.BaseName().value());
  }
  return names;
}

// X3 x3fix-eacces r1 m3: a save first removes the temporary files an
// earlier save of the same file left when the browser died before its
// rename: regular files named exactly as the atomic writer names them.
// Every other name stays, as does a link or a folder with such a name, and
// the link's target.
TEST_F(MagicanEnvFileDiskTest, SaveRemovesTheTemporaryFilesOfACrashedSave) {
  const base::FilePath folder = file_.path.DirName();
  ASSERT_TRUE(base::CreateDirectory(folder));
  ASSERT_TRUE(base::WriteFile(file_.path, "A=1\n"));
  const auto temporary = [](std::string_view identifier) {
    return base::FormatTemporaryFileName(identifier, /*hidden=*/true).value();
  };
  const std::string stale = temporary(".env.Ab12Cd");
  const std::string stale_shared = temporary(".env.zZ09aB");
  ASSERT_TRUE(base::WriteFile(folder.Append(stale), "OPENAI_API_KEY=old\n"));
  ASSERT_TRUE(base::SetPosixFilePermissions(folder.Append(stale), 0600));
  ASSERT_TRUE(base::WriteFile(folder.Append(stale_shared), "B=old\n"));
  ASSERT_TRUE(base::SetPosixFilePermissions(folder.Append(stale_shared), 0644));
  const std::set<std::string> kept = {
      ".env",
      "notes.txt",
      // Another file's, or another writer's.
      temporary(".env.development.Ab12Cd"),
      temporary("magician.toml.Ab12Cd"),
      ".env.Ab12Cd",
      // Not the name, a dot and six letters or digits.
      temporary(".env.Ab12C"),
      temporary(".env.Ab12Cde"),
      temporary(".env.Ab-2Cd"),
      temporary(".envxAb12Cd"),
  };
  for (const std::string& name : kept) {
    if (name != ".env") {
      ASSERT_TRUE(base::WriteFile(folder.Append(name), "K=v\n")) << name;
    }
  }
  const base::FilePath target = dir_.GetPath().Append("target.env");
  ASSERT_TRUE(base::WriteFile(target, "T=1\n"));
  const std::string link = temporary(".env.Link12");
  ASSERT_TRUE(base::CreateSymbolicLink(target, folder.Append(link)));
  const std::string folder_name = temporary(".env.Dir123");
  ASSERT_TRUE(base::CreateDirectory(folder.Append(folder_name)));

  EnvValueEdit edit;
  edit.key = "B";
  edit.value = "2";
  ASSERT_TRUE(SaveEnvValue(file_, edit).has_value());

  std::set<std::string> expected = kept;
  expected.insert(link);
  expected.insert(folder_name);
  const std::vector<std::string> names = NamesIn(folder);
  EXPECT_EQ(std::set<std::string>(names.begin(), names.end()), expected);
  EXPECT_TRUE(base::IsLink(folder.Append(link)));
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(target, &written));
  EXPECT_EQ(written, "T=1\n");
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, "A=1\n\n# Added by Magican Desktop\nB=2\n");
}

// X3 s6 r1 I2: a save is a compare-and-swap. Whatever another writer does
// to the file between the save's read and its rename (Magican Desktop's
// editor or its key migration, which take no browser lease), the save
// writes nothing, answers a fixed text, and leaves no temporary file; the
// other writer's file is kept as it left it.
TEST_F(MagicanEnvFileDiskTest, SaveRefusesWhenTheFileChangesMeanwhile) {
  constexpr std::string_view kBefore = "A=1\nB=2\n";
  constexpr std::string_view kDesktop = "A=1\nB=2\nDESKTOP=x\n";
  const base::FilePath folder = file_.path.DirName();
  ASSERT_TRUE(base::CreateDirectory(folder));
  const base::FilePath moved = dir_.GetPath().Append("desktop.tmp");
  EnvValueEdit edit;
  edit.key = "B";
  edit.value = "3";

  struct Case {
    const char* what;
    base::RepeatingClosure change;
    // What the path holds afterwards; nullopt for nothing.
    std::optional<std::string_view> left;
  };
  const std::vector<Case> cases = {
      {"written in place", base::BindLambdaForTesting([&] {
         ASSERT_TRUE(base::WriteFile(file_.path, kDesktop));
       }),
       kDesktop},
      {"replaced by a rename, as Desktop's atomic write does",
       base::BindLambdaForTesting([&] {
         ASSERT_TRUE(base::WriteFile(moved, kDesktop));
         ASSERT_TRUE(base::Move(moved, file_.path));
       }),
       kDesktop},
      {"the same bytes written again, with a new modification time",
       base::BindLambdaForTesting([&] {
         ASSERT_TRUE(base::WriteFile(file_.path, kBefore));
         ASSERT_TRUE(base::TouchFile(file_.path, base::Time::Now(),
                                     base::Time::Now() + base::Hours(1)));
       }),
       kBefore},
      {"its mode changed", base::BindLambdaForTesting([&] {
         ASSERT_TRUE(base::SetPosixFilePermissions(file_.path, 0600));
       }),
       kBefore},
      {"deleted", base::BindLambdaForTesting([&] {
         ASSERT_TRUE(base::DeleteFile(file_.path));
       }),
       std::nullopt},
  };
  for (const Case& c : cases) {
    ASSERT_TRUE(base::WriteFile(file_.path, kBefore));
    ASSERT_TRUE(base::SetPosixFilePermissions(file_.path, 0644));
    int calls = 0;
    EXPECT_EQ(ErrorOf(SaveEnvValueForTesting(file_, edit,
                                             [&] {
                                               ++calls;
                                               c.change.Run();
                                             })),
              kEnvFileChangedText)
        << c.what;
    EXPECT_EQ(calls, 1) << c.what;
    std::string written;
    if (c.left) {
      ASSERT_TRUE(base::ReadFileToString(file_.path, &written)) << c.what;
      EXPECT_EQ(written, *c.left) << c.what;
      EXPECT_EQ(NamesIn(folder), std::vector<std::string>{".env"}) << c.what;
    } else {
      EXPECT_FALSE(base::PathExists(file_.path)) << c.what;
      EXPECT_TRUE(NamesIn(folder).empty()) << c.what;
    }
  }

  // Nothing at the path when the save read it, and a file there before the
  // rename: Desktop's new file is kept.
  ASSERT_TRUE(base::DeleteFile(file_.path));
  EXPECT_EQ(ErrorOf(SaveEnvValueForTesting(
                file_, edit,
                [&] { ASSERT_TRUE(base::WriteFile(file_.path, kDesktop)); })),
            kEnvFileChangedText);
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, kDesktop);

  // A link put at the path is a change too, and is not followed.
  ASSERT_TRUE(base::WriteFile(file_.path, kBefore));
  const base::FilePath target = dir_.GetPath().Append("target.env");
  ASSERT_TRUE(base::WriteFile(target, kDesktop));
  EXPECT_EQ(ErrorOf(SaveEnvValueForTesting(
                file_, edit,
                [&] {
                  ASSERT_TRUE(base::DeleteFile(file_.path));
                  ASSERT_TRUE(base::CreateSymbolicLink(target, file_.path));
                })),
            kEnvFileChangedText);
  EXPECT_TRUE(base::IsLink(file_.path));
  ASSERT_TRUE(base::ReadFileToString(target, &written));
  EXPECT_EQ(written, kDesktop);
  ASSERT_TRUE(base::DeleteFile(file_.path));

  // Unchanged: the save is written, and the seam ran once.
  ASSERT_TRUE(base::WriteFile(file_.path, kBefore));
  int calls = 0;
  ASSERT_TRUE(
      SaveEnvValueForTesting(file_, edit, [&] { ++calls; }).has_value());
  EXPECT_EQ(calls, 1);
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, "A=1\nB=3\n");
  EXPECT_EQ(NamesIn(folder), std::vector<std::string>{".env"});
  EXPECT_EQ(std::string_view(kEnvFileChangedText),
            "The environment file changed while saving. Reload and try "
            "again.");
}

// X3 s6 r1 I2: a save that carries the version of the snapshot the page
// edited from is refused, writing nothing, once the file has another text,
// even when the edit itself would apply cleanly. The current version, or
// none, saves.
TEST_F(MagicanEnvFileDiskTest, SaveRefusesAnOutOfDateVersion) {
  ASSERT_TRUE(base::CreateDirectory(file_.path.DirName()));
  ASSERT_TRUE(base::WriteFile(file_.path, "A=1\nB=2\n"));
  base::expected<base::DictValue, std::string> snapshot =
      ReadEnvSnapshot(file_);
  ASSERT_TRUE(snapshot.has_value());
  const std::string version = *snapshot->FindString("version");
  // Desktop changes B after the page read the snapshot.
  ASSERT_TRUE(base::WriteFile(file_.path, "A=1\nB=desktop\n"));
  EnvValueEdit edit;
  edit.key = "B";
  edit.value = "browser";
  edit.version = version;
  EXPECT_EQ(ErrorOf(SaveEnvValue(file_, edit)), kEnvFileChangedText);
  std::string written;
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, "A=1\nB=desktop\n");

  // From the current snapshot, the save is written, and answers the next
  // version.
  snapshot = ReadEnvSnapshot(file_);
  ASSERT_TRUE(snapshot.has_value());
  edit.version = *snapshot->FindString("version");
  snapshot = SaveEnvValue(file_, edit);
  ASSERT_TRUE(snapshot.has_value()) << snapshot.error();
  EXPECT_NE(*snapshot->FindString("version"), *edit.version);
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, "A=1\nB=browser\n");

  // Without a version, as the current page saves.
  edit.version = std::nullopt;
  edit.value = "again";
  ASSERT_TRUE(SaveEnvValue(file_, edit).has_value());
  ASSERT_TRUE(base::ReadFileToString(file_.path, &written));
  EXPECT_EQ(written, "A=1\nB=again\n");

  // A missing file has a version of its own.
  ASSERT_TRUE(base::DeleteFile(file_.path));
  snapshot = ReadEnvSnapshot(file_);
  ASSERT_TRUE(snapshot.has_value());
  edit.version = *snapshot->FindString("version");
  ASSERT_TRUE(base::WriteFile(file_.path, ""));
  EXPECT_EQ(ErrorOf(SaveEnvValue(file_, edit)), kEnvFileChangedText);
}

}  // namespace
}  // namespace magican::runtime
