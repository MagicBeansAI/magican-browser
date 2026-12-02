// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/container_api_keys.h"

#include <stdint.h>

#include <array>
#include <initializer_list>
#include <optional>
#include <set>
#include <utility>

#include "base/strings/strcat.h"
#include "base/strings/string_util.h"

namespace magican::runtime {
namespace {

constexpr std::string_view kTable = "api_keys";
constexpr std::string_view kOpenAiField = "openai_api_key";
constexpr std::string_view kAnthropicField = "anthropic_api_key";

// The error texts name the table and the fields, never a value.
constexpr char kNotATable[] =
    "magician.toml's api_keys must be an [api_keys] table of strings";
constexpr char kNotAString[] =
    "magician.toml's [api_keys] has a value that is not a single-line string";
constexpr char kUnreadable[] =
    "magician.toml could not be read for the container's API keys";

// The line breaks Apple Container's env-file reader splits on
// (CharacterSet.newlines), beyond \n, \v, \f and \r: U+0085, U+2028, U+2029.
constexpr std::array<std::string_view, 3> kUnicodeLineBreaks = {
    "\xC2\x85", "\xE2\x80\xA8", "\xE2\x80\xA9"};

bool IsBareKeyChar(char c) {
  return base::IsAsciiAlphaNumeric(c) || c == '_' || c == '-';
}

void AppendUtf8(uint32_t code_point, std::string* out) {
  if (code_point < 0x80) {
    out->push_back(static_cast<char>(code_point));
  } else if (code_point < 0x800) {
    out->push_back(static_cast<char>(0xC0 | (code_point >> 6)));
    out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
  } else if (code_point < 0x10000) {
    out->push_back(static_cast<char>(0xE0 | (code_point >> 12)));
    out->push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
  } else {
    out->push_back(static_cast<char>(0xF0 | (code_point >> 18)));
    out->push_back(static_cast<char>(0x80 | ((code_point >> 12) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
  }
}

// A cursor over the whole document. It follows every statement, so a line
// inside another table's multi-line string or array is never taken for an
// [api_keys] header, and keeps only that table's string values.
class ApiKeysReader {
 public:
  explicit ApiKeysReader(std::string_view text) : text_(text) {}

  // nullopt on success, else the error text.
  std::optional<std::string_view> Read() {
    while (true) {
      SkipBlankLinesAndComments();
      if (AtEnd()) {
        return std::nullopt;
      }
      const std::optional<std::string_view> error =
          Peek() == '[' ? ReadHeader() : ReadAssignment();
      if (error) {
        return error;
      }
      if (!RestOfLineIsBlank()) {
        return kUnreadable;
      }
    }
  }

  std::string TakeOpenAi() { return std::move(openai_); }
  std::string TakeAnthropic() { return std::move(anthropic_); }

 private:
  bool AtEnd() const { return i_ >= text_.size(); }
  char Peek() const { return text_[i_]; }
  bool StartsWith(std::string_view prefix) const {
    return text_.substr(i_).starts_with(prefix);
  }
  bool Consume(char c) {
    if (AtEnd() || Peek() != c) {
      return false;
    }
    ++i_;
    return true;
  }

  void SkipHorizontal() {
    while (!AtEnd() && (Peek() == ' ' || Peek() == '\t')) {
      ++i_;
    }
  }

  void SkipComment() {
    if (!AtEnd() && Peek() == '#') {
      while (!AtEnd() && Peek() != '\n') {
        ++i_;
      }
    }
  }

  // Whitespace, line breaks and comments, as between statements and inside
  // arrays and inline tables.
  void SkipBlankLinesAndComments() {
    while (!AtEnd()) {
      const char c = Peek();
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        ++i_;
      } else if (c == '#') {
        SkipComment();
      } else {
        return;
      }
    }
  }

  // After a statement: blanks, an optional comment, then a line end.
  bool RestOfLineIsBlank() {
    SkipHorizontal();
    SkipComment();
    if (AtEnd()) {
      return true;
    }
    if (Peek() == '\r') {
      ++i_;
    }
    return Consume('\n');
  }

  // A dotted key of bare and quoted parts, decoded.
  bool ReadKey(std::vector<std::string>* parts) {
    while (true) {
      SkipHorizontal();
      if (AtEnd()) {
        return false;
      }
      std::string part;
      if (StartsWith("\"\"\"") || StartsWith("'''")) {
        return false;
      }
      if (Peek() == '"') {
        if (!ReadBasicString(&part)) {
          return false;
        }
      } else if (Peek() == '\'') {
        if (!ReadLiteralString(&part)) {
          return false;
        }
      } else {
        const size_t start = i_;
        while (!AtEnd() && IsBareKeyChar(Peek())) {
          ++i_;
        }
        if (i_ == start) {
          return false;
        }
        part = std::string(text_.substr(start, i_ - start));
      }
      parts->push_back(std::move(part));
      SkipHorizontal();
      if (!Consume('.')) {
        return true;
      }
    }
  }

  std::optional<std::string_view> ReadHeader() {
    ++i_;
    const bool array_table = Consume('[');
    std::vector<std::string> parts;
    if (!ReadKey(&parts) || !Consume(']') || (array_table && !Consume(']'))) {
      return kUnreadable;
    }
    in_table_ = false;
    at_root_ = false;
    if (parts.front() != kTable) {
      return std::nullopt;
    }
    // [[api_keys]] and [api_keys.x] are not the table ApiKeysConfig reads.
    if (array_table || parts.size() != 1) {
      return kNotATable;
    }
    if (table_seen_) {
      return kUnreadable;
    }
    table_seen_ = true;
    in_table_ = true;
    return std::nullopt;
  }

  std::optional<std::string_view> ReadAssignment() {
    std::vector<std::string> parts;
    if (!ReadKey(&parts)) {
      return kUnreadable;
    }
    SkipHorizontal();
    if (!Consume('=')) {
      return kUnreadable;
    }
    SkipHorizontal();
    if (AtEnd()) {
      return kUnreadable;
    }
    if (in_table_) {
      // A dotted key here would make a sub-table of api_keys.
      if (parts.size() != 1) {
        return kNotAString;
      }
      if (StartsWith("\"\"\"") || StartsWith("'''") ||
          (Peek() != '"' && Peek() != '\'')) {
        return kNotAString;
      }
      std::string value;
      const bool read =
          Peek() == '"' ? ReadBasicString(&value) : ReadLiteralString(&value);
      if (!read) {
        return kUnreadable;
      }
      if (!keys_seen_.insert(parts.front()).second) {
        return kUnreadable;
      }
      if (parts.front() == kOpenAiField) {
        openai_ = std::move(value);
      } else if (parts.front() == kAnthropicField) {
        anthropic_ = std::move(value);
      }
      return std::nullopt;
    }
    // `api_keys = {...}` or `api_keys.openai_api_key = "..."` before any
    // header defines the table another way.
    if (at_root_ && parts.front() == kTable) {
      return kNotATable;
    }
    return SkipValue() ? std::nullopt
                       : std::optional<std::string_view>(kUnreadable);
  }

  // One TOML value outside [api_keys], checked only enough to find its end.
  bool SkipValue() {
    if (AtEnd()) {
      return false;
    }
    if (StartsWith("\"\"\"")) {
      return SkipMultiLineString('"', /*escapes=*/true);
    }
    if (StartsWith("'''")) {
      return SkipMultiLineString('\'', /*escapes=*/false);
    }
    std::string ignored;
    switch (Peek()) {
      case '"':
        return ReadBasicString(&ignored);
      case '\'':
        return ReadLiteralString(&ignored);
      case '[':
        return SkipArray();
      case '{':
        return SkipInlineTable();
      default:
        break;
    }
    const size_t start = i_;
    while (!AtEnd()) {
      const char c = Peek();
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ',' ||
          c == ']' || c == '}' || c == '#') {
        break;
      }
      ++i_;
    }
    return i_ > start;
  }

  bool SkipMultiLineString(char quote, bool escapes) {
    i_ += 3;
    const std::string closing(3, quote);
    while (!AtEnd()) {
      if (escapes && Peek() == '\\') {
        i_ += 2;
        continue;
      }
      if (StartsWith(closing)) {
        i_ += 3;
        // Up to two quotes may end the content before the delimiter.
        for (int n = 0; n < 2 && !AtEnd() && Peek() == quote; ++n) {
          ++i_;
        }
        return true;
      }
      ++i_;
    }
    return false;
  }

  bool SkipArray() {
    ++i_;
    while (true) {
      SkipBlankLinesAndComments();
      if (Consume(']')) {
        return true;
      }
      if (!SkipValue()) {
        return false;
      }
      SkipBlankLinesAndComments();
      if (Consume(']')) {
        return true;
      }
      if (!Consume(',')) {
        return false;
      }
    }
  }

  bool SkipInlineTable() {
    ++i_;
    while (true) {
      SkipBlankLinesAndComments();
      if (Consume('}')) {
        return true;
      }
      std::vector<std::string> ignored;
      if (!ReadKey(&ignored)) {
        return false;
      }
      SkipHorizontal();
      if (!Consume('=')) {
        return false;
      }
      SkipHorizontal();
      if (!SkipValue()) {
        return false;
      }
      SkipBlankLinesAndComments();
      if (Consume('}')) {
        return true;
      }
      if (!Consume(',')) {
        return false;
      }
    }
  }

  // A single-line basic string with TOML's escapes, as the toml crate
  // decodes it. A raw control character other than tab is malformed.
  bool ReadBasicString(std::string* decoded) {
    ++i_;
    while (!AtEnd()) {
      const unsigned char c = static_cast<unsigned char>(Peek());
      if (c == '"') {
        ++i_;
        return true;
      }
      if ((c < 0x20 && c != '\t') || c == 0x7F) {
        return false;
      }
      ++i_;
      if (c != '\\') {
        decoded->push_back(static_cast<char>(c));
        continue;
      }
      if (AtEnd()) {
        return false;
      }
      const char escape = Peek();
      ++i_;
      switch (escape) {
        case 'b':
          decoded->push_back('\b');
          break;
        case 't':
          decoded->push_back('\t');
          break;
        case 'n':
          decoded->push_back('\n');
          break;
        case 'f':
          decoded->push_back('\f');
          break;
        case 'r':
          decoded->push_back('\r');
          break;
        case '"':
          decoded->push_back('"');
          break;
        case '\\':
          decoded->push_back('\\');
          break;
        case 'u':
          if (!ReadUnicode(4, decoded)) {
            return false;
          }
          break;
        case 'U':
          if (!ReadUnicode(8, decoded)) {
            return false;
          }
          break;
        default:
          return false;
      }
    }
    return false;
  }

  bool ReadLiteralString(std::string* decoded) {
    ++i_;
    while (!AtEnd()) {
      const unsigned char c = static_cast<unsigned char>(Peek());
      if (c == '\'') {
        ++i_;
        return true;
      }
      if ((c < 0x20 && c != '\t') || c == 0x7F) {
        return false;
      }
      decoded->push_back(static_cast<char>(c));
      ++i_;
    }
    return false;
  }

  bool ReadUnicode(int digits, std::string* decoded) {
    uint32_t code_point = 0;
    for (int n = 0; n < digits; ++n) {
      if (AtEnd() || !base::IsHexDigit(Peek())) {
        return false;
      }
      code_point = (code_point << 4) |
                   static_cast<uint32_t>(base::HexDigitToInt(Peek()));
      ++i_;
    }
    if (code_point > 0x10FFFF ||
        (code_point >= 0xD800 && code_point <= 0xDFFF)) {
      return false;
    }
    AppendUtf8(code_point, decoded);
    return true;
  }

  const std::string_view text_;
  size_t i_ = 0;
  // Before the first header, where a root key can define api_keys.
  bool at_root_ = true;
  bool in_table_ = false;
  bool table_seen_ = false;
  std::set<std::string> keys_seen_;
  std::string openai_;
  std::string anthropic_;
};

// Whether an env-file line keeps `value` exactly.
bool FitsEnvFileLine(std::string_view value) {
  if (value.size() > kMaxContainerApiKeyBytes ||
      !base::IsStringUTF8AllowingNoncharacters(value)) {
    return false;
  }
  for (const char c : value) {
    if (c == '\0' || c == '\n' || c == '\r' || c == '\v' || c == '\f') {
      return false;
    }
  }
  for (std::string_view line_break : kUnicodeLineBreaks) {
    if (value.find(line_break) != std::string_view::npos) {
      return false;
    }
  }
  return true;
}

}  // namespace

base::expected<ContainerApiKeys, std::string> ReadContainerApiKeys(
    ContainerApiKeysReadKey,
    std::string_view toml) {
  ApiKeysReader reader(toml);
  if (const std::optional<std::string_view> error = reader.Read()) {
    return base::unexpected(std::string(*error));
  }
  ContainerApiKeys keys;
  keys.openai_api_key_ = reader.TakeOpenAi();
  keys.anthropic_api_key_ = reader.TakeAnthropic();
  return keys;
}

ContainerApiKeys::ContainerApiKeys() = default;
ContainerApiKeys::ContainerApiKeys(ContainerApiKeys&&) = default;
ContainerApiKeys& ContainerApiKeys::operator=(ContainerApiKeys&&) = default;
ContainerApiKeys::~ContainerApiKeys() = default;

bool ContainerApiKeys::empty() const {
  return openai_api_key_.empty() && anthropic_api_key_.empty();
}

std::vector<std::string_view> ContainerApiKeys::Names() const {
  std::vector<std::string_view> names;
  if (!openai_api_key_.empty()) {
    names.push_back(kOpenAiApiKeyEnv);
  }
  if (!anthropic_api_key_.empty()) {
    names.push_back(kAnthropicApiKeyEnv);
  }
  return names;
}

base::expected<std::string, std::string> ContainerApiKeys::EnvFileContents()
    const {
  std::string contents;
  for (const auto& [name, value] :
       {std::pair<std::string_view, std::string_view>(kOpenAiApiKeyEnv,
                                                      openai_api_key_),
        std::pair<std::string_view, std::string_view>(kAnthropicApiKeyEnv,
                                                      anthropic_api_key_)}) {
    if (value.empty()) {
      continue;
    }
    if (!FitsEnvFileLine(value)) {
      return base::unexpected(base::StrCat(
          {"The ", name,
           " value in magician.toml's [api_keys] cannot be passed to the "
           "container: it has a line break or NUL, is not UTF-8, or is too "
           "long"}));
    }
    base::StrAppend(&contents, {name, "=", value, "\n"});
  }
  return contents;
}

std::string ContainerApiKeys::Redact(std::string_view text) const {
  // Marked on the original text, so replacing one value first can never
  // break up an occurrence of the other (self r1 m1).
  std::vector<bool> covered(text.size(), false);
  for (const std::string* value : {&openai_api_key_, &anthropic_api_key_}) {
    if (value->empty()) {
      continue;
    }
    for (size_t at = text.find(*value); at != std::string_view::npos;
         at = text.find(*value, at + 1)) {
      if (value->size() < kMinRedactableApiKeyBytes) {
        return kRedactionWithheld;
      }
      for (size_t i = at; i < at + value->size(); ++i) {
        covered[i] = true;
      }
    }
  }
  std::string redacted;
  size_t i = 0;
  while (i < text.size()) {
    if (!covered[i]) {
      redacted.push_back(text[i]);
      ++i;
      continue;
    }
    redacted.append(kRedactedValue);
    while (i < text.size() && covered[i]) {
      ++i;
    }
  }
  return redacted;
}

}  // namespace magican::runtime
