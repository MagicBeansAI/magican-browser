// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/closed_scalar_json.h"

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

}  // namespace

bool ReadClosedScalarTokens(std::string_view valid_json,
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
    } else {
      const auto end = input.find_first_of(",}");
      if (end == std::string_view::npos) {
        return false;
      }
      field = base::TrimWhitespaceASCII(input.substr(0, end), base::TRIM_ALL);
      input.remove_prefix(end);
    }
    input = base::TrimWhitespaceASCII(input, base::TRIM_LEADING);
  }
  return input == "}";
}

}  // namespace magican::apps_owner
