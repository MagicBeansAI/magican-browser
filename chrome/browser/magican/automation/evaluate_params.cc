// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/evaluate_params.h"

#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

#include "base/strings/strcat.h"
#include "base/strings/string_util.h"

namespace magican::automation {

namespace {

// JavaScript's \s, ASCII part, which is what the extension's regexes met in
// practice.
size_t SkipSpace(std::string_view text, size_t pos) {
  while (pos < text.size() && base::IsAsciiWhitespace(text[pos])) {
    ++pos;
  }
  return pos;
}

// Matches `token` at `pos` and returns the position after it.
std::optional<size_t> Expect(std::string_view text,
                             size_t pos,
                             std::string_view token) {
  if (text.substr(pos, token.size()) != token) {
    return std::nullopt;
  }
  return pos + token.size();
}

// Matches `tokens` from the start of `text`, allowing whitespace between them
// (not before the first). Returns the position after the last token.
std::optional<size_t> ExpectSequence(
    std::string_view text,
    std::initializer_list<std::string_view> tokens) {
  size_t pos = 0;
  bool first = true;
  for (std::string_view token : tokens) {
    std::optional<size_t> next =
        Expect(text, first ? pos : SkipSpace(text, pos), token);
    if (!next) {
      return std::nullopt;
    }
    pos = *next;
    first = false;
  }
  return pos;
}

// /^\(\s*\(\s*\)\s*=>/ : returns the length of the match.
std::optional<size_t> MatchSyncArrowIife(std::string_view text) {
  return ExpectSequence(text, {"(", "(", ")", "=>"});
}

// /^\(\s*async\s*\(\s*\)\s*=>/
bool MatchAsyncArrowIife(std::string_view text) {
  return ExpectSequence(text, {"(", "async", "(", ")", "=>"}).has_value();
}

bool Contains(std::string_view text, std::string_view needle) {
  return text.find(needle) != std::string_view::npos;
}

}  // namespace

base::DictValue PrepareEvaluateParams(const base::DictValue& params) {
  base::DictValue result = params.Clone();
  const std::string* raw = params.FindString("expression");
  if (!raw) {
    return result;
  }
  const std::string_view expr =
      base::TrimWhitespaceASCII(*raw, base::TRIM_ALL);
  if (expr.empty()) {
    return result;
  }
  const bool has_await = Contains(expr, "await ");

  if (base::StartsWith(expr, "(function") ||
      base::StartsWith(expr, "(async function")) {
    // Already an IIFE: make it async when its body awaits.
    if (has_await && !base::StartsWith(expr, "(async function")) {
      constexpr std::string_view kSync = "(function";
      result.Set("expression",
                 base::StrCat({"(async function", expr.substr(kSync.size())}));
    }
    if (has_await) {
      result.Set("awaitPromise", true);
    }
    return result;
  }
  if (std::optional<size_t> arrow = MatchSyncArrowIife(expr)) {
    // A sync arrow IIFE whose body awaits is made async.
    if (has_await) {
      result.Set("expression",
                 base::StrCat({"(async () =>", expr.substr(*arrow)}));
      result.Set("awaitPromise", true);
    }
    return result;
  }
  if (MatchAsyncArrowIife(expr)) {
    return result;
  }
  if (Contains(expr, "const ") || Contains(expr, "let ") ||
      Contains(expr, "class ") || has_await) {
    result.Set("replMode", true);
    result.Set("awaitPromise", true);
  }
  return result;
}

}  // namespace magican::automation
