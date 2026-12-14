// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings/settings_document.h"

#include <stdint.h>

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"

namespace magican::settings {

namespace {

constexpr char kApiKeys[] = "api_keys";
constexpr char kMalformed[] = "settings document is malformed";
constexpr char kTooLarge[] = "settings document is too large";
constexpr char kApiKeysError[] = "api_keys are not accepted";
constexpr char kPresenceError[] = "presence helper path is not allowed";
constexpr char kSpeechError[] =
    "speech helper path is not the installed helper";
constexpr char kIoError[] = "settings document could not be saved";
constexpr char kTrailing[] = "trailing bytes after the settings frame";

struct Section {
  std::string name;
  bool array_table = false;
  size_t begin = 0;
  size_t end = 0;
};

struct Assignment {
  std::string section;
  std::string key;
  size_t value_begin = 0;
  size_t value_end = 0;
  bool is_string = false;
  std::string decoded;
  bool array_table = false;
};

struct Doc {
  std::string text;
  std::vector<Section> sections;
  std::vector<Assignment> assignments;
};

bool IsReadSection(std::string_view name) {
  return name == "general" || name == "voice" || name == "orb" ||
         name == "host_gateway" || name == kApiKeys;
}

bool RejectsInlineTable(std::string_view section) {
  return IsReadSection(section);
}

bool IsBareChar(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
         (c >= '0' && c <= '9') || c == '_' || c == '-';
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

class Parser {
 public:
  explicit Parser(std::string text,
                  bool read_route_tables = false,
                  bool read_arming_tables = false)
      : text_(std::move(text)),
        read_route_tables_(read_route_tables),
        read_arming_tables_(read_arming_tables) {}

  std::optional<Doc> Parse() {
    if (text_.find('\0') != std::string::npos || !base::IsStringUTF8(text_)) {
      return std::nullopt;
    }
    while (true) {
      SkipWsAndComments();
      if (i_ >= text_.size()) {
        break;
      }
      if (text_[i_] == '[') {
        if (!ParseSection()) {
          return std::nullopt;
        }
        continue;
      }
      if (!ParseAssignment()) {
        return std::nullopt;
      }
    }
    Doc doc;
    doc.text = std::move(text_);
    doc.sections = std::move(sections_);
    doc.assignments = std::move(assignments_);
    return doc;
  }

  std::optional<std::vector<std::string>> ReadStringArray() {
    std::vector<std::string> values;
    if (!StartsWith("[") || !ParseArray(&values) || i_ != text_.size()) {
      return std::nullopt;
    }
    return values;
  }

 private:
  bool ParseSection() {
    const size_t begin = i_;
    ++i_;
    bool array_table = false;
    if (i_ < text_.size() && text_[i_] == '[') {
      array_table = true;
      ++i_;
    }
    SkipHorizontal();
    std::string name;
    if (!ParseKeyName(&name) || name.empty()) {
      return false;
    }
    SkipHorizontal();
    if (!Consume(']')) {
      return false;
    }
    if (array_table && !Consume(']')) {
      return false;
    }
    if (!RestOfLineIsComment()) {
      return false;
    }
    if (!sections_.empty()) {
      sections_.back().end = begin;
    }
    if (!array_table && !section_names_.insert(name).second) {
      return false;
    }
    sections_.push_back(Section{name, array_table, begin, text_.size()});
    section_ = std::move(name);
    array_table_ = array_table;
    seen_.clear();
    return true;
  }

  bool ParseAssignment() {
    std::string key;
    if (!ParseKeyName(&key) || key.empty()) {
      return false;
    }
    SkipHorizontal();
    if (!Consume('=')) {
      return false;
    }
    SkipWsAndComments();
    // Inline general, voice, and orb tables are the same fields as `[section]`
    // keys. Arming opts into voice and orb so a disabled gesture is not
    // replaced by the Desktop default. Route reads keep their own set.
    const bool arming_table =
        read_arming_tables_ && (key == "voice" || key == "orb");
    if (read_route_tables_ && section_.empty() && StartsWith("{") &&
        (key == "general" || key == "network" || key == "host_gateway" ||
         key == "updates" || arming_table)) {
      return section_names_.insert(key).second && seen_.insert(key).second &&
             ParseInlineTable(key) && RestOfLineIsComment();
    }
    // `host_gateway = { macos_speech_helper_bin = "..." }` is the table this
    // store checks, written as a preamble inline table. Serde would load it.
    // `api_keys = { ... }` is left to parse so the rejection stays kApiKeys.
    if (section_.empty() && i_ < text_.size() && text_[i_] == '{' &&
        key != kApiKeys && IsReadSection(key)) {
      return false;
    }
    const size_t value_begin = i_;
    bool is_string = false;
    std::string decoded;
    if (!ParseValue(&is_string, &decoded)) {
      return false;
    }
    if (!seen_.insert(key).second) {
      return false;
    }
    assignments_.push_back(Assignment{section_, std::move(key), value_begin, i_,
                                      is_string, std::move(decoded),
                                      array_table_});
    return true;
  }

  bool ParseKeyName(std::string* name) {
    if (i_ >= text_.size()) {
      return false;
    }
    if (text_[i_] == '"' || text_[i_] == '\'') {
      bool is_string = false;
      if (!ParseValue(&is_string, name) || !is_string) {
        return false;
      }
      return true;
    }
    if (!IsBareChar(text_[i_])) {
      return false;
    }
    const size_t start = i_;
    while (i_ < text_.size() && IsBareChar(text_[i_])) {
      ++i_;
    }
    while (i_ < text_.size() && text_[i_] == '.') {
      ++i_;
      const size_t part = i_;
      while (i_ < text_.size() && IsBareChar(text_[i_])) {
        ++i_;
      }
      if (i_ == part) {
        return false;
      }
    }
    *name = text_.substr(start, i_ - start);
    return true;
  }

  bool ParseValue(bool* is_string, std::string* decoded) {
    *is_string = false;
    decoded->clear();
    if (i_ >= text_.size()) {
      return false;
    }
    if (StartsWith("\"\"\"") || StartsWith("'''")) {
      return false;
    }
    if (text_[i_] == '"') {
      *is_string = true;
      return ParseBasicString(decoded);
    }
    if (text_[i_] == '\'') {
      *is_string = true;
      return ParseLiteralString(decoded);
    }
    if (text_[i_] == '{') {
      if (RejectsInlineTable(section_)) {
        return false;
      }
      return ParseInlineTable();
    }
    if (text_[i_] == '[') {
      return ParseArray();
    }
    const size_t start = i_;
    while (i_ < text_.size() && !BareStops(text_[i_])) {
      ++i_;
    }
    return i_ > start;
  }

  bool ParseBasicString(std::string* decoded) {
    ++i_;
    while (i_ < text_.size()) {
      const unsigned char c = static_cast<unsigned char>(text_[i_]);
      if (c == '"') {
        ++i_;
        return true;
      }
      if (c == '\n' || c == '\r' || (c < 0x20 && c != '\t')) {
        return false;
      }
      if (c != '\\') {
        decoded->push_back(static_cast<char>(c));
        ++i_;
        continue;
      }
      ++i_;
      if (i_ >= text_.size()) {
        return false;
      }
      const char escape = text_[i_++];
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
          if (!ParseUnicode(4, decoded)) {
            return false;
          }
          break;
        case 'U':
          if (!ParseUnicode(8, decoded)) {
            return false;
          }
          break;
        default:
          return false;
      }
    }
    return false;
  }

  bool ParseLiteralString(std::string* decoded) {
    ++i_;
    while (i_ < text_.size()) {
      const unsigned char c = static_cast<unsigned char>(text_[i_]);
      if (c == '\'') {
        ++i_;
        return true;
      }
      if (c == '\n' || c == '\r' || (c < 0x20 && c != '\t')) {
        return false;
      }
      decoded->push_back(static_cast<char>(c));
      ++i_;
    }
    return false;
  }

  bool ParseUnicode(int digits, std::string* decoded) {
    uint32_t code_point = 0;
    for (int n = 0; n < digits; ++n) {
      if (i_ >= text_.size()) {
        return false;
      }
      const char c = text_[i_++];
      code_point <<= 4;
      if (c >= '0' && c <= '9') {
        code_point += static_cast<uint32_t>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        code_point += static_cast<uint32_t>(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        code_point += static_cast<uint32_t>(c - 'A' + 10);
      } else {
        return false;
      }
    }
    if (code_point > 0x10FFFF ||
        (code_point >= 0xD800 && code_point <= 0xDFFF)) {
      return false;
    }
    AppendUtf8(code_point, decoded);
    return true;
  }

  bool ParseArray(std::vector<std::string>* strings = nullptr) {
    ++i_;
    while (true) {
      SkipWsAndComments();
      if (Consume(']')) {
        return true;
      }
      bool is_string = false;
      std::string decoded;
      if (!ParseValue(&is_string, &decoded) || (strings && !is_string)) {
        return false;
      }
      if (strings) {
        strings->push_back(std::move(decoded));
      }
      SkipWsAndComments();
      if (Consume(']')) {
        return true;
      }
      if (!Consume(',')) {
        return false;
      }
    }
  }

  bool ParseInlineTable(std::string_view route_section = {}) {
    ++i_;
    while (true) {
      SkipWsAndComments();
      if (Consume('}')) {
        return true;
      }
      std::string key;
      if (!ParseKeyName(&key)) {
        return false;
      }
      SkipWsAndComments();
      if (!Consume('=')) {
        return false;
      }
      SkipWsAndComments();
      const size_t value_begin = i_;
      bool is_string = false;
      std::string decoded;
      if (!ParseValue(&is_string, &decoded)) {
        return false;
      }
      if (!route_section.empty()) {
        assignments_.push_back(
            Assignment{std::string(route_section), std::move(key), value_begin,
                       i_, is_string, std::move(decoded), false});
      }
      SkipWsAndComments();
      if (Consume('}')) {
        return true;
      }
      if (!Consume(',')) {
        return false;
      }
    }
  }

  bool RestOfLineIsComment() {
    SkipHorizontal();
    if (i_ < text_.size() && text_[i_] == '#') {
      while (i_ < text_.size() && text_[i_] != '\n') {
        ++i_;
      }
    }
    return i_ >= text_.size() || text_[i_] == '\n' || text_[i_] == '\r';
  }

  void SkipHorizontal() {
    while (i_ < text_.size() && (text_[i_] == ' ' || text_[i_] == '\t')) {
      ++i_;
    }
  }

  void SkipWsAndComments() {
    while (i_ < text_.size()) {
      const char c = text_[i_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        ++i_;
        continue;
      }
      if (c == '#') {
        while (i_ < text_.size() && text_[i_] != '\n') {
          ++i_;
        }
        continue;
      }
      break;
    }
  }

  bool Consume(char expected) {
    if (i_ < text_.size() && text_[i_] == expected) {
      ++i_;
      return true;
    }
    return false;
  }

  bool StartsWith(std::string_view token) const {
    return text_.compare(i_, token.size(), token) == 0;
  }

  static bool BareStops(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '#' ||
           c == ',' || c == ']' || c == '}' || c == '[' || c == '{';
  }

  std::string text_;
  const bool read_route_tables_;
  const bool read_arming_tables_;
  size_t i_ = 0;
  std::string section_;
  bool array_table_ = false;
  std::set<std::string> section_names_;
  std::set<std::string> seen_;
  std::vector<Section> sections_;
  std::vector<Assignment> assignments_;
};

const Section* FindSection(const Doc& doc, std::string_view name) {
  for (const Section& section : doc.sections) {
    if (!section.array_table && section.name == name) {
      return &section;
    }
  }
  return nullptr;
}

const Assignment* FindKey(const Doc& doc,
                          std::string_view section,
                          std::string_view key) {
  for (const Assignment& assignment : doc.assignments) {
    if (assignment.array_table) {
      continue;
    }
    if (assignment.section == section && assignment.key == key) {
      return &assignment;
    }
  }
  return nullptr;
}

std::string RawValue(const Doc& doc, const Assignment& assignment) {
  return doc.text.substr(assignment.value_begin,
                         assignment.value_end - assignment.value_begin);
}

// nullopt when a value in the section is not a string. An absent section is
// an empty map, not a failure: callers that need "section present" check
// FindSection themselves.
std::optional<std::map<std::string, std::string>> StringMap(
    const Doc& doc,
    std::string_view section) {
  std::map<std::string, std::string> values;
  for (const Assignment& assignment : doc.assignments) {
    if (assignment.array_table || assignment.section != section) {
      continue;
    }
    if (!assignment.is_string) {
      return std::nullopt;
    }
    values.emplace(assignment.key, assignment.decoded);
  }
  return values;
}

// A dotted `section.key` in the preamble is the same field as `[section] key`.
// `[[api_keys]]` and a dotted `api_keys.*` are not the table the bridge keeps.
bool DisallowedApiKeysShape(const Doc& doc) {
  for (const Section& section : doc.sections) {
    if (section.array_table && section.name == kApiKeys) {
      return true;
    }
    // `[api_keys.openai]` is not the table the bridge keeps, and a caller
    // view that only erases `[api_keys]` would return whatever it holds.
    if (base::StartsWith(section.name, "api_keys.",
                         base::CompareCase::SENSITIVE)) {
      return true;
    }
  }
  for (const Assignment& assignment : doc.assignments) {
    if (assignment.key == kApiKeys ||
        base::StartsWith(assignment.key, "api_keys.",
                         base::CompareCase::SENSITIVE)) {
      return true;
    }
  }
  return false;
}

bool DuplicateFields(const Doc& doc) {
  std::set<std::pair<std::string, std::string>> seen;
  for (const Assignment& assignment : doc.assignments) {
    if (assignment.array_table) {
      continue;
    }
    std::string section = assignment.section;
    std::string key = assignment.key;
    if (section.empty()) {
      const size_t dot = key.find('.');
      if (dot != std::string::npos &&
          key.find('.', dot + 1) == std::string::npos) {
        section = key.substr(0, dot);
        key = key.substr(dot + 1);
      }
    }
    if (!seen.emplace(std::move(section), std::move(key)).second) {
      return true;
    }
  }
  return false;
}

const Assignment* FindField(const Doc& doc,
                            std::string_view section,
                            std::string_view key) {
  if (const Assignment* found = FindKey(doc, section, key)) {
    return found;
  }
  return FindKey(doc, "", std::string(section) + "." + std::string(key));
}

bool RawDiffers(const Doc& written,
                const Doc& current,
                std::string_view section,
                std::string_view key) {
  const Assignment* left = FindField(written, section, key);
  const Assignment* right = FindField(current, section, key);
  if (!left && !right) {
    return false;
  }
  if (!left || !right) {
    return true;
  }
  return RawValue(written, *left) != RawValue(current, *right);
}

std::string ErrorJson(std::string_view error) {
  base::DictValue dict;
  dict.Set("ok", false);
  dict.Set("error", error);
  std::optional<std::string> json = base::WriteJsonWithOptions(
      dict, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
  if (!json) {
    return "{\"ok\":false,\"error\":\"settings document is malformed\"}";
  }
  return *json;
}

std::optional<std::string> OkJson(std::string_view document,
                                  const DocumentResult& result) {
  base::DictValue apply;
  apply.Set("gesture", result.gesture);
  apply.Set("mic", result.mic);
  apply.Set("shortcut", result.shortcut);
  apply.Set("keep_awake", result.keep_awake);
  base::DictValue dict;
  dict.Set("ok", true);
  dict.Set("document", document);
  dict.Set("apply", std::move(apply));
  return base::WriteJsonWithOptions(
      dict, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
}

std::optional<int> ParsePort(std::string_view raw) {
  raw = base::TrimWhitespaceASCII(raw, base::TRIM_ALL);
  int radix = 10;
  if (raw.starts_with("0x")) {
    radix = 16;
  } else if (raw.starts_with("0o")) {
    radix = 8;
  } else if (raw.starts_with("0b")) {
    radix = 2;
  }
  const bool negative = radix == 10 && raw.starts_with('-');
  if (radix != 10) {
    raw.remove_prefix(2);
  } else if (negative || raw.starts_with('+')) {
    raw.remove_prefix(1);
  }
  if (raw.empty() || (radix == 10 && raw.size() > 1 && raw.front() == '0')) {
    return std::nullopt;
  }
  int value = 0;
  bool after_digit = false;
  for (const char c : raw) {
    if (c == '_' && after_digit) {
      after_digit = false;
      continue;
    }
    int digit = radix;
    if (c >= '0' && c <= '9') {
      digit = c - '0';
    } else if (c >= 'a' && c <= 'f') {
      digit = c - 'a' + 10;
    } else if (c >= 'A' && c <= 'F') {
      digit = c - 'A' + 10;
    }
    if (digit >= radix || value > (65535 - digit) / radix) {
      return std::nullopt;
    }
    value = value * radix + digit;
    after_digit = true;
  }
  return after_digit && (!negative || value == 0) ? std::optional(value)
                                                  : std::nullopt;
}

bool ApplyString(const Doc& doc,
                 std::string* dest,
                 std::string_view section,
                 std::string_view key) {
  const Assignment* field = FindField(doc, section, key);
  if (!field) {
    return true;
  }
  if (!field->is_string || field->decoded.find('\0') != std::string::npos) {
    return false;
  }
  *dest = field->decoded;
  return true;
}

bool ApplyPort(const Doc& doc,
               int* dest,
               std::string_view section,
               std::string_view key) {
  const Assignment* field = FindField(doc, section, key);
  if (!field) {
    return true;
  }
  if (field->is_string) {
    return false;
  }
  const std::optional<int> port = ParsePort(RawValue(doc, *field));
  if (!port) {
    return false;
  }
  *dest = *port;
  return true;
}

bool ApplyBool(const Doc& doc,
               bool* dest,
               std::string_view section,
               std::string_view key) {
  const Assignment* field = FindField(doc, section, key);
  if (!field) {
    return true;
  }
  if (field->is_string) {
    return false;
  }
  const std::string raw(
      base::TrimWhitespaceASCII(RawValue(doc, *field), base::TRIM_ALL));
  if (raw != "true" && raw != "false") {
    return false;
  }
  *dest = raw == "true";
  return true;
}

bool IsBlank(std::string_view value) {
  return base::TrimWhitespace(base::UTF8ToUTF16(value), base::TRIM_ALL).empty();
}

// The copied section always ends in a newline, so the following header cannot
// glue onto the last value when the on-disk section was the end of the file.
std::string SectionText(const Doc& doc, const Section& section) {
  std::string text =
      doc.text.substr(section.begin, section.end - section.begin);
  if (text.empty() || text.back() != '\n') {
    text.push_back('\n');
  }
  return text;
}

}  // namespace

const char* DocumentErrorText(DocumentError error) {
  switch (error) {
    case DocumentError::kMalformed:
      return kMalformed;
    case DocumentError::kTooLarge:
      return kTooLarge;
    case DocumentError::kApiKeys:
      return kApiKeysError;
    case DocumentError::kPresenceHelper:
      return kPresenceError;
    case DocumentError::kSpeechHelper:
      return kSpeechError;
    case DocumentError::kIo:
      return kIoError;
  }
  return kMalformed;
}

base::expected<std::string, DocumentError> SettingsForCaller(
    std::string_view on_disk) {
  if (on_disk.size() > kMaxSettingsDocumentBytes) {
    return base::unexpected(DocumentError::kTooLarge);
  }
  if (on_disk.empty()) {
    return std::string();
  }
  std::optional<Doc> doc = Parser(std::string(on_disk)).Parse();
  if (!doc) {
    return base::unexpected(DocumentError::kMalformed);
  }
  if (DisallowedApiKeysShape(*doc)) {
    return base::unexpected(DocumentError::kApiKeys);
  }
  if (DuplicateFields(*doc)) {
    return base::unexpected(DocumentError::kMalformed);
  }
  const Section* section = FindSection(*doc, kApiKeys);
  if (!section) {
    return std::string(on_disk);
  }
  std::string visible(on_disk);
  visible.erase(section->begin, section->end - section->begin);
  return visible;
}

std::optional<SettingsValue> ReadSettingsValue(std::string_view on_disk,
                                               std::string_view section,
                                               std::string_view key) {
  if (on_disk.size() > kMaxSettingsDocumentBytes || section == kApiKeys) {
    return std::nullopt;
  }
  std::optional<Doc> doc = Parser(std::string(on_disk)).Parse();
  if (!doc || DuplicateFields(*doc) || DisallowedApiKeysShape(*doc)) {
    return std::nullopt;
  }
  const Assignment* field = FindField(*doc, section, key);
  if (!field) {
    return std::nullopt;
  }
  if (field->is_string) {
    return SettingsValue{true, field->decoded};
  }
  return SettingsValue{false, RawValue(*doc, *field)};
}

namespace {

bool IsBareKey(std::string_view key) {
  return !key.empty() && std::ranges::all_of(key, IsBareChar);
}

// End of the line that holds `offset`, past its newline when it has one.
size_t LineEnd(const std::string& text, size_t offset) {
  const size_t newline = text.find('\n', offset);
  return newline == std::string::npos ? text.size() : newline + 1;
}

size_t LineBegin(const std::string& text, size_t offset) {
  const size_t newline = text.rfind('\n', offset);
  return newline == std::string::npos ? 0 : newline + 1;
}

// The field is the only assignment on its line, its value is on that line,
// and only a comment follows it.
bool FieldOwnsItsLine(const Doc& doc, const Assignment& field) {
  const std::string& text = doc.text;
  const size_t line_end = LineEnd(text, field.value_begin);
  if (field.value_end > line_end ||
      text.find('\n', field.value_begin) < field.value_end) {
    return false;
  }
  const size_t line_begin = LineBegin(text, field.value_begin);
  for (const Assignment& other : doc.assignments) {
    if (&other != &field && other.value_begin >= line_begin &&
        other.value_begin < line_end) {
      return false;
    }
  }
  const std::string_view rest = base::TrimWhitespaceASCII(
      std::string_view(text).substr(field.value_end,
                                    line_end - field.value_end),
      base::TRIM_ALL);
  return rest.empty() || rest.front() == '#';
}

// A preamble dotted key `section.x`: a new `[section]` would redefine it.
bool PreambleDefinesSection(const Doc& doc, std::string_view section) {
  const std::string prefix = std::string(section) + ".";
  for (const Assignment& assignment : doc.assignments) {
    if (assignment.section.empty() && !assignment.array_table &&
        (assignment.key == section || assignment.key.starts_with(prefix))) {
      return true;
    }
  }
  return false;
}

}  // namespace

std::string TomlBasicString(std::string_view value) {
  std::string out = "\"";
  for (const char c : value) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\t':
        out += "\\t";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\r':
        out += "\\r";
        break;
      default: {
        const unsigned char byte = static_cast<unsigned char>(c);
        if (byte < 0x20 || byte == 0x7f) {
          base::StringAppendF(&out, "\\u%04X", static_cast<unsigned>(byte));
        } else {
          out.push_back(c);
        }
      }
    }
  }
  out.push_back('"');
  return out;
}

base::expected<std::string, DocumentError> EditSettingsFields(
    std::string_view document,
    base::span<const SettingsFieldEdit> edits) {
  if (document.size() > kMaxSettingsDocumentBytes) {
    return base::unexpected(DocumentError::kTooLarge);
  }
  std::string text(document);
  for (const SettingsFieldEdit& edit : edits) {
    if (!IsBareKey(edit.section) || edit.section == kApiKeys ||
        !IsBareKey(edit.key)) {
      return base::unexpected(DocumentError::kMalformed);
    }
    std::optional<Doc> doc = Parser(text).Parse();
    if (!doc || DuplicateFields(*doc)) {
      return base::unexpected(DocumentError::kMalformed);
    }
    if (DisallowedApiKeysShape(*doc)) {
      return base::unexpected(DocumentError::kApiKeys);
    }
    if (FindKey(*doc, "", edit.section)) {
      return base::unexpected(DocumentError::kMalformed);
    }
    if (const Assignment* field = FindField(*doc, edit.section, edit.key)) {
      if (!FieldOwnsItsLine(*doc, *field)) {
        return base::unexpected(DocumentError::kMalformed);
      }
      if (edit.remove) {
        const size_t begin = LineBegin(text, field->value_begin);
        text.erase(begin, LineEnd(text, field->value_begin) - begin);
      } else {
        text.replace(field->value_begin, field->value_end - field->value_begin,
                     edit.toml_value);
      }
      continue;
    }
    if (edit.remove) {
      continue;
    }
    const std::string line =
        std::string(edit.key) + " = " + edit.toml_value + "\n";
    if (const Section* section = FindSection(*doc, edit.section)) {
      const size_t at = section->end;
      text.insert(at, at > 0 && text[at - 1] != '\n' ? "\n" + line : line);
      continue;
    }
    if (PreambleDefinesSection(*doc, edit.section)) {
      return base::unexpected(DocumentError::kMalformed);
    }
    if (!text.empty() && text.back() != '\n') {
      text.push_back('\n');
    }
    text += "[" + std::string(edit.section) + "]\n" + line;
  }
  if (text.size() > kMaxSettingsDocumentBytes) {
    return base::unexpected(DocumentError::kTooLarge);
  }
  std::optional<Doc> edited = Parser(text).Parse();
  if (!edited || DuplicateFields(*edited)) {
    return base::unexpected(DocumentError::kMalformed);
  }
  return text;
}

namespace {

std::string ReadStringField(std::string_view on_disk,
                            std::string_view section,
                            std::string_view key) {
  if (on_disk.size() > kMaxSettingsDocumentBytes) {
    return {};
  }
  std::optional<Doc> doc = Parser(std::string(on_disk)).Parse();
  if (!doc || DuplicateFields(*doc) || DisallowedApiKeysShape(*doc)) {
    return {};
  }
  if (FindKey(*doc, "", section) ||
      std::ranges::any_of(doc->sections, [section](const Section& table) {
        return table.array_table && table.name == section;
      })) {
    return {};
  }
  const Assignment* value = FindField(*doc, section, key);
  if (!value || !value->is_string ||
      value->decoded.find('\0') != std::string::npos) {
    return {};
  }
  return value->decoded;
}

}  // namespace

std::string ReadRuntimeRoot(std::string_view on_disk) {
  return ReadStringField(on_disk, "general", "runtime_root");
}

std::string ReadEngineBaseUrl(std::string_view on_disk) {
  return ReadStringField(on_disk, "network", "engine_base_url");
}

std::optional<std::string> ReadSettingsEngineUrl(std::string_view on_disk) {
  if (on_disk.size() > kMaxSettingsDocumentBytes) {
    return std::nullopt;
  }
  const auto document = Parser(std::string(on_disk)).Parse();
  if (!document || DuplicateFields(*document) ||
      FindKey(*document, "", "network") ||
      std::ranges::any_of(document->sections, [](const Section& table) {
        return table.array_table && table.name == "network";
      })) {
    return std::nullopt;
  }
  const auto* engine = FindField(*document, "network", "engine_base_url");
  if (engine && (!engine->is_string ||
                 engine->decoded.find(char{0}) != std::string::npos)) {
    return std::nullopt;
  }
  if (engine &&
      !base::TrimWhitespaceASCII(engine->decoded, base::TRIM_ALL).empty()) {
    return std::string(base::TrimWhitespaceASCII(
        std::string_view(engine->decoded), base::TRIM_ALL));
  }
  const auto* port = FindField(*document, "network", "magician_port");
  if (!port) {
    return "http://127.0.0.1:3002";
  }
  int number = 0;
  if (port->is_string ||
      !base::StringToInt(RawValue(*document, *port), &number) || number <= 0 ||
      number > 65535) {
    return std::nullopt;
  }
  return base::StrCat({"http://127.0.0.1:", base::NumberToString(number)});
}

RouteSettings ReadRouteSettings(std::string_view on_disk) {
  if (on_disk.size() > kMaxSettingsDocumentBytes) {
    return {};
  }
  const std::optional<Doc> doc =
      Parser(std::string(on_disk), /*read_route_tables=*/true).Parse();
  if (!doc || DuplicateFields(*doc) || DisallowedApiKeysShape(*doc) ||
      FindKey(*doc, "", "general") || FindKey(*doc, "", "network") ||
      FindKey(*doc, "", "host_gateway")) {
    return {};
  }
  for (const Section& section : doc->sections) {
    if (section.array_table &&
        (section.name == "general" || section.name == "network" ||
         section.name == "host_gateway")) {
      return {};
    }
  }

  std::string runtime_root;
  if (!ApplyString(*doc, &runtime_root, "general", "runtime_root")) {
    return {};
  }
  const std::string trimmed_root = base::UTF16ToUTF8(
      base::TrimWhitespace(base::UTF8ToUTF16(runtime_root), base::TRIM_ALL));
  if (!trimmed_root.empty() &&
      !base::FilePath::FromUTF8Unsafe(trimmed_root).IsAbsolute()) {
    return {};
  }

  const RouteSettings defaults;
  RouteSettings settings;
  if (!ApplyBool(*doc, &settings.gateway_enabled, "host_gateway", "enabled") ||
      !ApplyString(*doc, &settings.bind_host, "host_gateway", "bind_host") ||
      !ApplyPort(*doc, &settings.gateway_port, "host_gateway", "port") ||
      !ApplyString(*doc, &settings.runtime_url, "host_gateway",
                   "runtime_url") ||
      !ApplyString(*doc, &settings.local_url, "host_gateway", "local_url") ||
      !ApplyString(*doc, &settings.ui_url, "host_gateway", "ui_url") ||
      !ApplyPort(*doc, &settings.magician_port, "network", "magician_port") ||
      !ApplyPort(*doc, &settings.magicutor_port, "network", "magicutor_port") ||
      !ApplyString(*doc, &settings.engine_base_url, "network",
                   "engine_base_url")) {
    return {};
  }

  // This affects the published metadata, not the canonical gateway listener.
  if (IsBlank(settings.bind_host)) {
    settings.bind_host = defaults.bind_host;
  }
  const std::string port_scoped_url = "http://" + settings.bind_host + ":" +
                                      std::to_string(settings.gateway_port);
  settings.runtime_url_uses_local_address =
      IsBlank(settings.runtime_url) ||
      settings.runtime_url == defaults.runtime_url;
  if (settings.runtime_url_uses_local_address) {
    settings.runtime_url = port_scoped_url;
  }
  if (IsBlank(settings.local_url) || settings.local_url == defaults.local_url) {
    settings.local_url = port_scoped_url;
  }
  if (IsBlank(settings.ui_url)) {
    settings.ui_url = defaults.ui_url;
  }
  return settings;
}

std::optional<VoiceSettings> ReadVoiceSettings(std::string_view on_disk) {
  if (on_disk.size() > kMaxSettingsDocumentBytes) {
    return std::nullopt;
  }
  auto doc = Parser(std::string(on_disk)).Parse();
  if (!doc || DuplicateFields(*doc) || DisallowedApiKeysShape(*doc) ||
      FindKey(*doc, "", "network")) {
    return std::nullopt;
  }
  VoiceSettings settings;
  const auto read = [&doc](const char* section, const char* key,
                           std::string& value) {
    const auto* field = FindField(*doc, section, key);
    if (!field) {
      return true;
    }
    if (!field->is_string || field->decoded.size() > 2048 ||
        field->decoded.find('\0') != std::string::npos) {
      return false;
    }
    value =
        std::string(base::TrimWhitespaceASCII(field->decoded, base::TRIM_ALL));
    return true;
  };
  if (!read("network", "engine_base_url", settings.engine_origin) ||
      !read("voice", "default_thread_id", settings.thread) ||
      !read("voice", "live_ptt_realtime_profile", settings.realtime_profile) ||
      !read("voice", "voice_mode", settings.ptt_mode) ||
      !read("orb", "voice_mode", settings.orb_mode)) {
    return std::nullopt;
  }
  const auto read_bool = [&doc](const char* section, const char* key,
                                bool& value) {
    const auto* field = FindField(*doc, section, key);
    if (!field) {
      return true;
    }
    const auto raw = RawValue(*doc, *field);
    if (raw != "true" && raw != "false") {
      return false;
    }
    value = raw == "true";
    return true;
  };
  if (!read_bool("voice", "retain_voice_note_audio", settings.retain_audio) ||
      !read_bool("voice", "output_muted", settings.output_muted) ||
      !read_bool("orb", "enabled", settings.orb_enabled) ||
      !read_bool("orb", "armed_on_battery", settings.armed_on_battery)) {
    return std::nullopt;
  }
  const auto read_duration = [&doc](const char* key, int minimum, int maximum,
                                    int& value) {
    const auto* field = FindField(*doc, "orb", key);
    if (!field) {
      return true;
    }
    int parsed = 0;
    if (!base::StringToInt(RawValue(*doc, *field), &parsed) || parsed < 0) {
      return false;
    }
    value = std::clamp(parsed, minimum, maximum);
    return true;
  };
  if (!read_duration("leash_minutes", 5, 240, settings.orb_leash_minutes) ||
      !read_duration("follow_up_seconds", 1, 60,
                     settings.orb_follow_up_seconds)) {
    return std::nullopt;
  }
  if (settings.engine_origin.empty()) {
    int port = 3002;
    if (const auto* field = FindField(*doc, "network", "magician_port");
        field && (!base::StringToInt(RawValue(*doc, *field), &port) ||
                  port < 1 || port > 65535)) {
      return std::nullopt;
    }
    settings.engine_origin = "http://127.0.0.1:" + base::NumberToString(port);
  }
  if (settings.thread.empty()) {
    settings.thread = VoiceSettings().thread;
  }
  if (settings.realtime_profile.empty()) {
    settings.realtime_profile = VoiceSettings().realtime_profile;
  }
  return settings;
}

namespace {

std::string FoldGesture(std::string_view raw) {
  std::string text(base::TrimWhitespaceASCII(raw, base::TRIM_ALL));
  const auto replace = [&text](std::string_view from, std::string_view to) {
    for (size_t pos = 0; (pos = text.find(from, pos)) != std::string::npos;) {
      text.replace(pos, from.size(), to);
      pos += to.size();
    }
  };
  replace("\xE2\x8C\xA5", " option ");
  replace("\xE2\x8C\x83", " control ");
  replace("\xE2\x87\xA7", " shift ");
  replace("\xE2\x8C\x98", " command ");
  std::string folded;
  folded.reserve(text.size());
  bool pending_space = false;
  for (unsigned char c : text) {
    if (c == ' ' || c == '\t') {
      pending_space = !folded.empty();
      continue;
    }
    if (pending_space) {
      folded.push_back(' ');
      pending_space = false;
    }
    folded.push_back(base::ToLowerASCII(static_cast<char>(c)));
  }
  return folded;
}

enum class OptionHand { kLeft, kRight, kOff, kUnsupported };

OptionHand ParseOptionHand(std::string_view folded) {
  if (folded == "disabled" || folded == "none" || folded == "off") {
    return OptionHand::kOff;
  }
  if (folded == "double left option" || folded == "double leftoption" ||
      folded == "left option left option" ||
      folded == "leftoption leftoption" || folded == "double option" ||
      folded == "double opt") {
    return OptionHand::kLeft;
  }
  if (folded == "double right option" || folded == "double rightoption" ||
      folded == "right option right option" ||
      folded == "rightoption rightoption") {
    return OptionHand::kRight;
  }
  return OptionHand::kUnsupported;
}

enum class HoldDuty { kNone, kPtt, kNote };

HoldDuty HoldDutyForMode(std::string_view mode) {
  if (mode == "realtime" || mode == "live" || mode == "call") {
    return HoldDuty::kPtt;
  }
  if (mode == "recording" || mode == "dictate" || mode == "dictation") {
    return HoldDuty::kNote;
  }
  return HoldDuty::kNone;
}

}  // namespace

std::optional<VoiceArming> ReadVoiceArming(std::string_view on_disk) {
  if (on_disk.size() > kMaxSettingsDocumentBytes) {
    return std::nullopt;
  }
  auto doc = Parser(std::string(on_disk), /*read_route_tables=*/true,
                    /*read_arming_tables=*/true)
                 .Parse();
  if (!doc || DuplicateFields(*doc) || DisallowedApiKeysShape(*doc)) {
    return std::nullopt;
  }
  // A non-table preamble value is not a readable choice. Refusing it avoids
  // applying the Left Option / recording default over that shape.
  if (FindKey(*doc, "", "general") || FindKey(*doc, "", "voice") ||
      FindKey(*doc, "", "orb")) {
    return std::nullopt;
  }
  for (const Section& section : doc->sections) {
    if (section.array_table &&
        (section.name == "general" || section.name == "voice" ||
         section.name == "orb")) {
      return std::nullopt;
    }
  }
  if (doc->assignments.empty() && doc->sections.empty()) {
    return VoiceArming();
  }

  const Assignment* gesture =
      FindField(*doc, "general", "quick_overlay_gesture");
  OptionHand hand = OptionHand::kLeft;
  if (gesture) {
    if (!gesture->is_string) {
      return std::nullopt;
    }
    const auto text =
        base::TrimWhitespaceASCII(gesture->decoded, base::TRIM_ALL);
    const std::string_view raw = text.empty()
                                     ? std::string_view("Double Left Option")
                                     : std::string_view(text);
    hand = ParseOptionHand(FoldGesture(raw));
  }

  const Assignment* mode_field = FindField(*doc, "voice", "voice_mode");
  std::string mode = "recording";
  if (mode_field) {
    if (!mode_field->is_string) {
      return std::nullopt;
    }
    const auto text =
        base::TrimWhitespaceASCII(mode_field->decoded, base::TRIM_ALL);
    if (!text.empty()) {
      mode = base::ToLowerASCII(text);
    }
  }
  const HoldDuty hold = HoldDutyForMode(mode);

  const Assignment* wake_field = FindField(*doc, "orb", "wake_enabled");
  bool wake_enabled = false;
  if (wake_field) {
    const auto raw = RawValue(*doc, *wake_field);
    if (raw == "true") {
      wake_enabled = true;
    } else if (raw == "false") {
      wake_enabled = false;
    } else {
      return std::nullopt;
    }
  }

  std::string phrase;
  if (const Assignment* phrases = FindField(*doc, "orb", "wake_phrases")) {
    auto values = Parser(RawValue(*doc, *phrases)).ReadStringArray();
    if (!values) {
      return std::nullopt;
    }
    bool saw_phrase = false;
    for (const std::string& raw : *values) {
      const auto trimmed = base::TrimWhitespaceASCII(raw, base::TRIM_ALL);
      if (trimmed.empty()) {
        continue;
      }
      saw_phrase = true;
      if (trimmed.size() <= 128) {
        phrase = std::string(trimmed);
      }
      break;
    }
    if (phrase.empty() && wake_enabled && !saw_phrase) {
      phrase = "hey assistant";
    }
  } else if (wake_enabled) {
    phrase = "hey assistant";
  }

  bool armed_on_battery = true;
  if (const Assignment* battery = FindField(*doc, "orb", "armed_on_battery")) {
    // Copy the view. RawValue's temporary does not outlive this statement.
    const std::string raw(
        base::TrimWhitespaceASCII(RawValue(*doc, *battery), base::TRIM_ALL));
    if (raw == "true") {
      armed_on_battery = true;
    } else if (raw == "false") {
      armed_on_battery = false;
    } else {
      return std::nullopt;
    }
  }

  VoiceArming arming;
  arming.armed_on_battery = armed_on_battery;
  std::string composer_shortcut = *arming.composer_shortcut;
  if (ApplyString(*doc, &composer_shortcut, "general",
                  "quick_overlay_shortcut") &&
      composer_shortcut.size() <= 128) {
    arming.composer_shortcut = std::move(composer_shortcut);
  } else {
    arming.composer_shortcut.reset();
  }
  // The Voice note and live hold-to-talk chords (N38-family decision:
  // registered by the browser's own accelerator listener). An empty
  // saved value clears the chord; a malformed one registers nothing.
  std::string voice_note_shortcut =
      arming.voice_note_shortcut.value_or(std::string());
  if (ApplyString(*doc, &voice_note_shortcut, "voice",
                  "voice_note_shortcut") &&
      !voice_note_shortcut.empty() && voice_note_shortcut.size() <= 128) {
    arming.voice_note_shortcut = std::move(voice_note_shortcut);
  } else {
    arming.voice_note_shortcut.reset();
  }
  std::string live_ptt_shortcut =
      arming.live_ptt_shortcut.value_or(std::string());
  if (ApplyString(*doc, &live_ptt_shortcut, "voice",
                  "live_ptt_shortcut") &&
      !live_ptt_shortcut.empty() && live_ptt_shortcut.size() <= 128) {
    arming.live_ptt_shortcut = std::move(live_ptt_shortcut);
  } else {
    arming.live_ptt_shortcut.reset();
  }
  if (!ApplyString(*doc, &arming.orb_shortcut, "orb", "hotkey") ||
      arming.orb_shortcut.size() > 128) {
    arming.orb_shortcut.clear();
  }
  const bool gesture_on =
      hand == OptionHand::kLeft || hand == OptionHand::kRight;
  if (wake_enabled && !phrase.empty()) {
    arming.duty = "wake";
    arming.wake_phrase = std::move(phrase);
    arming.gesture = gesture_on;
    arming.right_option = gesture_on && hand == OptionHand::kRight;
    return arming;
  }
  if (gesture_on && hold != HoldDuty::kNone) {
    arming.duty = hold == HoldDuty::kPtt ? "ptt" : "note";
    arming.gesture = true;
    arming.right_option = hand == OptionHand::kRight;
  }
  return arming;
}

std::optional<double> ReadOrbDockY(std::string_view on_disk) {
  if (on_disk.size() > kMaxSettingsDocumentBytes) {
    return std::nullopt;
  }
  auto doc = Parser(std::string(on_disk)).Parse();
  if (!doc || DuplicateFields(*doc)) {
    return std::nullopt;
  }
  const auto* dock = FindField(*doc, "orb", "dock_y");
  double fraction = 0;
  if (!dock || !base::StringToDouble(RawValue(*doc, *dock), &fraction) ||
      !std::isfinite(fraction) || fraction < 0 || fraction > 1) {
    return std::nullopt;
  }
  return fraction;
}

std::optional<std::string> ApplyOrbSettingsPatch(
    std::string_view on_disk,
    const OrbSettingsPatch& patch) {
  if (on_disk.size() > kMaxSettingsDocumentBytes ||
      (patch.dock_y && (!std::isfinite(*patch.dock_y) || *patch.dock_y < 0 ||
                        *patch.dock_y > 1))) {
    return std::nullopt;
  }
  std::string next(on_disk);
  const auto apply = [&next](const char* section, const char* key,
                             const std::optional<std::string>& value) {
    auto doc = Parser(next).Parse();
    if (!doc || DuplicateFields(*doc) || DisallowedApiKeysShape(*doc)) {
      return false;
    }
    if (const auto* existing = FindField(*doc, section, key)) {
      if (value) {
        next.replace(existing->value_begin,
                     existing->value_end - existing->value_begin, *value);
      } else {
        const size_t previous =
            existing->value_begin == 0
                ? std::string::npos
                : next.rfind('\n', existing->value_begin - 1);
        const size_t start = previous == std::string::npos ? 0 : previous + 1;
        const size_t line_end = next.find('\n', existing->value_end);
        next.erase(start, line_end == std::string::npos ? std::string::npos
                                                        : line_end + 1 - start);
      }
    } else if (value) {
      const std::string assignment = std::string(key) + " = " + *value + "\n";
      if (const auto* table = FindSection(*doc, section);
          table && !table->array_table) {
        const size_t index = table->end;
        next.insert(index, index && next[index - 1] != '\n' ? "\n" + assignment
                                                            : assignment);
      } else if (!FindKey(*doc, "", section)) {
        if (!next.empty() && next.back() != '\n') {
          next.push_back('\n');
        }
        next.append("[" + std::string(section) + "]\n" + assignment);
      } else {
        return false;
      }
    }
    return true;
  };
  if (patch.reset_placement) {
    for (const auto* field :
         {"resting_x", "resting_y", "expanded_x", "expanded_y", "dock_y"}) {
      if (!apply("orb", field, std::nullopt)) {
        return std::nullopt;
      }
    }
  }
  if ((patch.enabled &&
       !apply("orb", "enabled", *patch.enabled ? "true" : "false")) ||
      (patch.output_muted && !apply("voice", "output_muted",
                                    *patch.output_muted ? "true" : "false")) ||
      (patch.dock_y &&
       !apply("orb", "dock_y", base::NumberToString(*patch.dock_y))) ||
      next.size() > kMaxSettingsDocumentBytes ||
      !SettingsForCaller(next).has_value()) {
    return std::nullopt;
  }
  return next;
}

std::optional<AssistPolicy> ReadAssistPolicy(std::string_view on_disk) {
  if (on_disk.size() > kMaxSettingsDocumentBytes) {
    return std::nullopt;
  }
  auto doc = Parser(std::string(on_disk)).Parse();
  if (!doc || DuplicateFields(*doc) || DisallowedApiKeysShape(*doc)) {
    return std::nullopt;
  }
  if (FindKey(*doc, "", "contextual_assist")) {
    return std::nullopt;
  }
  AssistPolicy policy;
  if (const auto* enabled = FindField(*doc, "contextual_assist", "enabled")) {
    const auto value = RawValue(*doc, *enabled);
    if (value != "true" && value != "false") {
      return std::nullopt;
    }
    policy.enabled = value == "true";
  }
  if (const auto* excluded =
          FindField(*doc, "contextual_assist", "excluded_apps")) {
    auto apps = Parser(RawValue(*doc, *excluded)).ReadStringArray();
    if (!apps) {
      return std::nullopt;
    }
    policy.excluded_apps = std::move(*apps);
  }
  return policy;
}

std::optional<AssistSurfaceConfig> ReadAssistSurfaceConfig(
    std::string_view on_disk) {
  const std::optional<AssistPolicy> policy = ReadAssistPolicy(on_disk);
  if (!policy) {
    return std::nullopt;
  }
  auto doc = Parser(std::string(on_disk)).Parse();
  if (!doc) {
    return std::nullopt;
  }
  AssistSurfaceConfig config;
  config.enabled = policy->enabled;
  config.excluded_apps = policy->excluded_apps;
  const auto read_bool = [&doc](const char* key, bool& value) {
    const auto* field = FindField(*doc, "contextual_assist", key);
    if (!field) {
      return true;
    }
    const auto raw = RawValue(*doc, *field);
    if (raw != "true" && raw != "false") {
      return false;
    }
    value = raw == "true";
    return true;
  };
  if (!read_bool("show_on_selected_text", config.show_on_selected_text) ||
      !read_bool("show_in_writable_fields", config.show_in_writable_fields) ||
      !read_bool("explicit_hotkey_only", config.explicit_hotkey_only)) {
    return std::nullopt;
  }
  if (const auto* field =
          FindField(*doc, "contextual_assist", "default_personality")) {
    if (!field->is_string || field->decoded.size() > 128 ||
        field->decoded.find('\n') != std::string::npos ||
        field->decoded.find('\0') != std::string::npos) {
      return std::nullopt;
    }
    const std::string personality(
        base::TrimWhitespaceASCII(field->decoded, base::TRIM_ALL));
    if (!personality.empty()) {
      config.default_personality = personality;
    }
  }
  if (const auto* field = FindField(*doc, "network", "magician_port")) {
    int port = 0;
    if (!base::StringToInt(RawValue(*doc, *field), &port) || port < 1 ||
        port > 65535) {
      return std::nullopt;
    }
    config.magician_port = port;
  }
  return config;
}

std::optional<bool> ReadHostGatewayEnabled(std::string_view on_disk) {
  if (on_disk.size() > kMaxSettingsDocumentBytes) {
    return std::nullopt;
  }
  auto doc = Parser(std::string(on_disk)).Parse();
  if (!doc || DuplicateFields(*doc) || DisallowedApiKeysShape(*doc)) {
    return std::nullopt;
  }
  const auto* enabled = FindField(*doc, "host_gateway", "enabled");
  if (!enabled) {
    return true;
  }
  const auto value = RawValue(*doc, *enabled);
  return value == "true"    ? std::optional<bool>(true)
         : value == "false" ? std::optional<bool>(false)
                            : std::nullopt;
}

namespace {

std::optional<Doc> ReadGeneralPreferences(std::string_view on_disk) {
  if (on_disk.size() > kMaxSettingsDocumentBytes) {
    return std::nullopt;
  }
  // Desktop's serde accepts an inline general table and a [general] section.
  auto doc =
      Parser(std::string(on_disk), /*read_route_tables=*/true).Parse();
  if (!doc || DuplicateFields(*doc) || DisallowedApiKeysShape(*doc) ||
      FindKey(*doc, "", "general")) {
    return std::nullopt;
  }
  for (const Section& section : doc->sections) {
    if (section.array_table && section.name == "general") {
      return std::nullopt;
    }
  }
  return doc;
}

std::optional<bool> ReadGeneralBoolean(std::string_view on_disk,
                                       std::string_view key,
                                       std::optional<bool> fallback = true) {
  const auto doc = ReadGeneralPreferences(on_disk);
  if (!doc) {
    return std::nullopt;
  }
  if (!FindField(*doc, "general", key)) {
    return fallback;
  }
  bool enabled = false;
  if (!ApplyBool(*doc, &enabled, "general", key)) {
    return std::nullopt;
  }
  return enabled;
}

}  // namespace

std::optional<bool> ReadLaunchAtLogin(std::string_view on_disk) {
  return ReadGeneralBoolean(on_disk, "launch_at_login", std::nullopt);
}

std::optional<UpdatePreferences> ReadUpdatePreferences(
    std::string_view on_disk) {
  if (on_disk.size() > kMaxSettingsDocumentBytes) {
    return std::nullopt;
  }
  const auto doc =
      Parser(std::string(on_disk), /*read_route_tables=*/true).Parse();
  if (!doc || DuplicateFields(*doc) || DisallowedApiKeysShape(*doc) ||
      FindKey(*doc, "", "updates")) {
    return std::nullopt;
  }
  for (const Section& section : doc->sections) {
    if (section.array_table && section.name == "updates") {
      return std::nullopt;
    }
  }
  UpdatePreferences preferences;
  if (!ApplyBool(*doc, &preferences.auto_check, "updates", "auto_check") ||
      !ApplyBool(*doc, &preferences.auto_update_container, "updates",
                 "auto_update_container")) {
    return std::nullopt;
  }
  return preferences;
}

bool ShouldReconcileLaunchAtLogin(std::optional<bool> requested,
                                  std::optional<bool> applied,
                                  bool retirement_changed_login_item) {
  return requested && (requested != applied || retirement_changed_login_item);
}

std::optional<bool> ReadPreventSleep(std::string_view on_disk) {
  return ReadGeneralBoolean(on_disk, "prevent_sleep");
}

std::optional<bool> ReadNotificationsEnabled(std::string_view on_disk) {
  return ReadGeneralBoolean(on_disk, "notifications_enabled");
}

std::optional<ScreenShortcuts> ReadScreenShortcuts(std::string_view on_disk) {
  const auto doc = ReadGeneralPreferences(on_disk);
  if (!doc) {
    return std::nullopt;
  }
  ScreenShortcuts shortcuts = {"shift+alt+s", "shift+alt+a", "shift+alt+r",
                               "shift+alt+w"};
  constexpr std::array<std::string_view, 4> keys = {
      "screen_ask_shortcut", "screen_region_shortcut", "screen_clip_shortcut",
      "screen_watch_shortcut"};
  for (size_t i = 0; i < keys.size(); ++i) {
    if (!ApplyString(*doc, &shortcuts[i], "general", keys[i]) ||
        shortcuts[i].size() > 128) {
      shortcuts[i].clear();
    }
  }
  return shortcuts;
}

base::expected<std::string, DocumentError> KeepRunSetupOwnedFields(
    std::string_view current,
    std::string_view proposed) {
  if (current.size() > kMaxSettingsDocumentBytes ||
      proposed.size() > kMaxSettingsDocumentBytes) {
    return base::unexpected(DocumentError::kTooLarge);
  }
  std::optional<Doc> had = Parser(std::string(current)).Parse();
  std::optional<Doc> sent = Parser(std::string(proposed)).Parse();
  if (!had || !sent) {
    return base::unexpected(DocumentError::kMalformed);
  }
  const Assignment* had_field = FindField(*had, "network", "expose_lan");
  const Assignment* sent_field = FindField(*sent, "network", "expose_lan");
  std::optional<std::string> had_value =
      had_field ? std::optional<std::string>(RawValue(*had, *had_field))
                : std::nullopt;
  // A new data folder is a new server identity: sharing does not survive
  // it (C2 re-check N-1). Raw text compared, so a respelling also turns it
  // off, which is the safe side.
  const auto raw = [](const Doc& doc, std::string_view section,
                      std::string_view key) -> std::optional<std::string> {
    const Assignment* field = FindField(doc, section, key);
    return field ? std::optional<std::string>(RawValue(doc, *field))
                 : std::nullopt;
  };
  if (had_value && *had_value != "false" &&
      raw(*had, "general", "runtime_root") !=
          raw(*sent, "general", "runtime_root")) {
    had_value.reset();
  }
  const std::optional<std::string> sent_value =
      sent_field ? std::optional<std::string>(RawValue(*sent, *sent_field))
                 : std::nullopt;
  if (had_value == sent_value) {
    return std::string(proposed);
  }
  const std::array<SettingsFieldEdit, 1> keep = {{
      {"network", "expose_lan", !had_value.has_value(),
       had_value.value_or(std::string())},
  }};
  return EditSettingsFields(proposed, keep);
}

base::expected<DocumentResult, DocumentError> ApplySetSettings(
    std::string_view current_text,
    std::string_view proposed_text,
    const base::FilePath& installed_speech_helper) {
  if (current_text.size() > kMaxSettingsDocumentBytes ||
      proposed_text.size() > kMaxSettingsDocumentBytes) {
    return base::unexpected(DocumentError::kTooLarge);
  }
  std::optional<Doc> current = Parser(std::string(current_text)).Parse();
  std::optional<Doc> proposed = Parser(std::string(proposed_text)).Parse();
  if (!current || !proposed || DuplicateFields(*current) ||
      DuplicateFields(*proposed) || DisallowedApiKeysShape(*proposed)) {
    if (current && proposed && DisallowedApiKeysShape(*proposed)) {
      return base::unexpected(DocumentError::kApiKeys);
    }
    return base::unexpected(DocumentError::kMalformed);
  }

  std::string output(proposed_text);
  const Section* current_keys = FindSection(*current, kApiKeys);
  const Section* proposed_keys = FindSection(*proposed, kApiKeys);
  if (current_keys && proposed_keys) {
    std::optional<std::map<std::string, std::string>> have =
        StringMap(*current, kApiKeys);
    std::optional<std::map<std::string, std::string>> sent =
        StringMap(*proposed, kApiKeys);
    if (!have || !sent || *have != *sent) {
      return base::unexpected(DocumentError::kApiKeys);
    }
    const std::string kept = SectionText(*current, *current_keys);
    output.replace(proposed_keys->begin,
                   proposed_keys->end - proposed_keys->begin, kept);
  } else if (current_keys) {
    if (!output.empty() && output.back() != '\n') {
      output.push_back('\n');
    }
    output.append(SectionText(*current, *current_keys));
  } else if (proposed_keys) {
    std::optional<std::map<std::string, std::string>> sent =
        StringMap(*proposed, kApiKeys);
    if (!sent || !sent->empty()) {
      return base::unexpected(DocumentError::kApiKeys);
    }
    output.erase(proposed_keys->begin,
                 proposed_keys->end - proposed_keys->begin);
  }
  if (output.size() > kMaxSettingsDocumentBytes) {
    return base::unexpected(DocumentError::kTooLarge);
  }

  std::optional<Doc> written = Parser(output).Parse();
  if (!written) {
    return base::unexpected(DocumentError::kMalformed);
  }

  if (const Assignment* presence =
          FindField(*written, "host_gateway", "macos_presence_host_bin")) {
    if (!presence->is_string || !presence->decoded.empty()) {
      return base::unexpected(DocumentError::kPresenceHelper);
    }
  }
  if (const Assignment* speech =
          FindField(*written, "host_gateway", "macos_speech_helper_bin")) {
    if (!speech->is_string ||
        (!speech->decoded.empty() &&
         speech->decoded != installed_speech_helper.value())) {
      return base::unexpected(DocumentError::kSpeechHelper);
    }
  }

  DocumentResult result;
  result.document = std::move(output);
  result.gesture =
      RawDiffers(*written, *current, "general", "quick_overlay_gesture") ||
      RawDiffers(*written, *current, "voice", "voice_note_gesture") ||
      RawDiffers(*written, *current, "orb", "wake_enabled");
  result.mic = RawDiffers(*written, *current, "voice", "voice_note_shortcut") ||
               RawDiffers(*written, *current, "voice", "live_ptt_shortcut") ||
               RawDiffers(*written, *current, "orb", "wake_enabled");
  result.shortcut =
      RawDiffers(*written, *current, "general", "quick_overlay_shortcut") ||
      RawDiffers(*written, *current, "orb", "hotkey") ||
      RawDiffers(*written, *current, "general", "screen_ask_shortcut") ||
      RawDiffers(*written, *current, "general", "screen_clip_shortcut") ||
      RawDiffers(*written, *current, "general", "screen_region_shortcut") ||
      RawDiffers(*written, *current, "general", "screen_watch_shortcut");
  result.keep_awake =
      RawDiffers(*written, *current, "general", "prevent_sleep");
  return result;
}

SettingsFrame ParseSettingsFrame(std::string_view bytes) {
  SettingsFrame frame;
  if (bytes.size() < sizeof(uint32_t)) {
    frame.status = FrameStatus::kMalformed;
    return frame;
  }
  const uint32_t length =
      static_cast<uint32_t>(static_cast<unsigned char>(bytes[0])) |
      (static_cast<uint32_t>(static_cast<unsigned char>(bytes[1])) << 8) |
      (static_cast<uint32_t>(static_cast<unsigned char>(bytes[2])) << 16) |
      (static_cast<uint32_t>(static_cast<unsigned char>(bytes[3])) << 24);
  if (length > kMaxSettingsFrameBytes) {
    frame.status = FrameStatus::kTooLarge;
    return frame;
  }
  if (bytes.size() < sizeof(uint32_t) + length) {
    frame.status = FrameStatus::kMalformed;
    return frame;
  }
  if (bytes.size() != sizeof(uint32_t) + length) {
    frame.status = FrameStatus::kTrailing;
    return frame;
  }
  frame.status = FrameStatus::kOk;
  frame.payload = bytes.substr(sizeof(uint32_t), length);
  return frame;
}

const char* FrameStatusText(FrameStatus status) {
  switch (status) {
    case FrameStatus::kOk:
      return "";
    case FrameStatus::kMalformed:
      return kMalformed;
    case FrameStatus::kTooLarge:
      return kTooLarge;
    case FrameStatus::kTrailing:
      return kTrailing;
  }
  return kMalformed;
}

SettingsResponse RespondToSettingsRequest(
    std::string_view current_on_disk,
    std::string_view request_json,
    const base::FilePath& installed_speech_helper) {
  SettingsResponse response;
  std::optional<base::DictValue> request =
      base::JSONReader::ReadDict(request_json, base::JSON_PARSE_RFC);
  if (!request) {
    response.json = ErrorJson(kMalformed);
    return response;
  }
  const std::string* op = request->FindString("op");
  if (!op || (*op != "get" && *op != "set")) {
    response.json = ErrorJson(kMalformed);
    return response;
  }
  for (const auto [key, value] : *request) {
    (void)value;
    if (key != "op" && !(key == "document" && *op == "set")) {
      response.json = ErrorJson(kMalformed);
      return response;
    }
  }
  if (*op == "get") {
    if (request->size() != 1) {
      response.json = ErrorJson(kMalformed);
      return response;
    }
    base::expected<std::string, DocumentError> visible =
        SettingsForCaller(current_on_disk);
    if (!visible.has_value()) {
      response.json = ErrorJson(DocumentErrorText(visible.error()));
      return response;
    }
    DocumentResult hints;
    std::optional<std::string> json = OkJson(*visible, hints);
    if (!json) {
      response.json = ErrorJson(kMalformed);
      return response;
    }
    if (json->size() > kMaxSettingsFrameBytes) {
      response.json = ErrorJson(kTooLarge);
      return response;
    }
    response.json = std::move(*json);
    return response;
  }
  if (request->size() != 2) {
    response.json = ErrorJson(kMalformed);
    return response;
  }
  const std::string* document = request->FindString("document");
  if (!document) {
    response.json = ErrorJson(kMalformed);
    return response;
  }
  base::expected<DocumentResult, DocumentError> applied =
      ApplySetSettings(current_on_disk, *document, installed_speech_helper);
  if (!applied.has_value()) {
    response.json = ErrorJson(DocumentErrorText(applied.error()));
    return response;
  }
  // The LAN opt-in is never set through this path (C2 swap r1 I-3).
  base::expected<std::string, DocumentError> kept =
      KeepRunSetupOwnedFields(current_on_disk, applied->document);
  if (!kept.has_value()) {
    response.json = ErrorJson(DocumentErrorText(kept.error()));
    return response;
  }
  applied->document = std::move(*kept);
  base::expected<std::string, DocumentError> visible =
      SettingsForCaller(applied->document);
  if (!visible.has_value()) {
    response.json = ErrorJson(DocumentErrorText(visible.error()));
    return response;
  }
  // The file cap and the frame cap are both 1 MiB. JSON quoting can push a
  // document that passed the file cap over the frame cap. Do not write in
  // that case: the caller would see a failed send after the file changed.
  std::optional<std::string> json = OkJson(*visible, *applied);
  if (!json) {
    response.json = ErrorJson(kMalformed);
    return response;
  }
  if (json->size() > kMaxSettingsFrameBytes) {
    response.json = ErrorJson(kTooLarge);
    return response;
  }
  response.write = true;
  response.document = std::move(applied->document);
  response.json = std::move(*json);
  return response;
}

}  // namespace magican::settings
