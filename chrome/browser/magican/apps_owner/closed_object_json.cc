// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/closed_object_json.h"

#include <algorithm>
#include <iterator>

#include "base/check_op.h"
#include "base/json/json_reader.h"
#include "base/strings/string_util.h"
#include "base/values.h"

namespace magican::apps_owner {
namespace {

std::string_view TakeStringToken(std::string_view& input) {
  if (!input.starts_with('"')) {
    return {};
  }
  for (size_t index = 1; index < input.size(); ++index) {
    if (input[index] == '\\') {
      ++index;
    } else if (input[index] == '"') {
      const auto token = input.substr(0, index + 1);
      input.remove_prefix(token.size());
      return token;
    }
  }
  return {};
}

// The main reader already checked matching delimiters and maximum depth.
std::string_view TakeContainerToken(std::string_view& input) {
  size_t depth = 0;
  for (size_t index = 0; index < input.size(); ++index) {
    switch (input[index]) {
      case '"': {
        auto trailing = input.substr(index);
        const auto string_token = TakeStringToken(trailing);
        if (string_token.empty()) {
          return {};
        }
        index += string_token.size() - 1;
        break;
      }
      case '[':
      case '{':
        ++depth;
        break;
      case ']':
      case '}':
        if (--depth == 0) {
          const auto value = input.substr(0, index + 1);
          input.remove_prefix(value.size());
          return value;
        }
        break;
    }
  }
  return {};
}

}  // namespace

bool ReadClosedObjectTokens(std::string_view valid_json,
                            base::span<const std::string_view> names,
                            base::span<std::string_view> fields) {
  DCHECK_EQ(names.size(), fields.size());
  auto input = base::TrimWhitespaceASCII(valid_json, base::TRIM_ALL);
  while (input.starts_with('{') || input.starts_with(',')) {
    input.remove_prefix(1);
    input = base::TrimWhitespaceASCII(input, base::TRIM_LEADING);
    const auto key =
        base::JSONReader::Read(TakeStringToken(input), base::JSON_PARSE_RFC);
    if (!key || !key->is_string()) {
      return false;
    }
    const auto found = std::ranges::find(names, key->GetString());
    if (found == names.end()) {
      return false;
    }
    auto& field = fields[static_cast<size_t>(
        std::ranges::distance(names.begin(), found))];
    input = base::TrimWhitespaceASCII(input, base::TRIM_LEADING);
    if (!field.empty() || !input.starts_with(':')) {
      return false;
    }
    input.remove_prefix(1);
    input = base::TrimWhitespaceASCII(input, base::TRIM_LEADING);
    if (input.starts_with('"')) {
      field = TakeStringToken(input);
    } else if (input.starts_with('[') || input.starts_with('{')) {
      field = TakeContainerToken(input);
    } else {
      const auto end = input.find_first_of(",}");
      if (end == std::string_view::npos) {
        return false;
      }
      field = base::TrimWhitespaceASCII(input.substr(0, end), base::TRIM_ALL);
      input.remove_prefix(end);
    }
    if (field.empty()) {
      return false;
    }
    input = base::TrimWhitespaceASCII(input, base::TRIM_LEADING);
  }
  return input == "}";
}

std::optional<std::vector<std::string_view>> ReadObjectArrayTokens(
    std::string_view valid_json,
    size_t maximum) {
  auto input = base::TrimWhitespaceASCII(valid_json, base::TRIM_ALL);
  std::vector<std::string_view> elements;
  if (!input.starts_with('[')) {
    return std::nullopt;
  }
  if (base::TrimWhitespaceASCII(input.substr(1), base::TRIM_LEADING) == "]") {
    return elements;
  }
  do {
    input.remove_prefix(1);
    input = base::TrimWhitespaceASCII(input, base::TRIM_LEADING);
    if (!input.starts_with('{') || elements.size() == maximum) {
      return std::nullopt;
    }
    auto value = TakeContainerToken(input);
    if (value.empty()) {
      return std::nullopt;
    }
    elements.push_back(value);
    input = base::TrimWhitespaceASCII(input, base::TRIM_LEADING);
  } while (input.starts_with(','));
  if (input != "]") {
    return std::nullopt;
  }
  return elements;
}

}  // namespace magican::apps_owner
