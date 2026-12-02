// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/surface_title.h"

#include <cstdint>

#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversion_utils.h"
#include "base/strings/utf_string_conversions.h"
#include "base/third_party/icu/icu_utf.h"

namespace magican::automation {

namespace {

constexpr size_t kMaxLabelCodePoints = 80;  // cdp_proxy.rs:62
constexpr size_t kMaxTitleUnits = 28;       // automation_surface.js:21
constexpr char16_t kMark = u'\u2731';       // ✱
constexpr char16_t kEllipsis = u'\u2026';   // …

// Rust's char::is_whitespace, Unicode White_Space (split_whitespace,
// cdp_proxy.rs:107).
bool IsUnicodeWhiteSpace(base_icu::UChar32 c) {
  return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 ||
         c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x2028 ||
         c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

// JavaScript's \s (automation_surface.js:63, :67): White_Space without
// U+0085, plus U+FEFF. Every member is a single UTF-16 unit.
bool IsJsSpace(char16_t c) {
  return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0xA0 || c == 0x1680 ||
         (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 ||
         c == 0x202F || c == 0x205F || c == 0x3000 || c == 0xFEFF;
}

// `text` with runs of \s as one space, trimmed (/\s+/g then trim()).
std::u16string CollapseJsSpaces(std::u16string_view text) {
  std::u16string out;
  bool pending_space = false;
  for (char16_t c : text) {
    if (IsJsSpace(c)) {
      pending_space = !out.empty();
      continue;
    }
    if (pending_space) {
      out.push_back(u' ');
      pending_space = false;
    }
    out.push_back(c);
  }
  return out;
}

}  // namespace

std::optional<std::string> NormalizeLaneLabel(std::string_view label) {
  std::string out;
  size_t kept = 0;
  bool pending_space = false;
  for (size_t i = 0; i < label.size() && kept < kMaxLabelCodePoints; ++i) {
    base_icu::UChar32 c = 0;
    if (!base::ReadUnicodeCharacter(label, &i, &c)) {
      c = 0xFFFD;
    }
    if (IsUnicodeWhiteSpace(c)) {
      pending_space = !out.empty();
      continue;
    }
    if (pending_space) {
      out.push_back(' ');
      ++kept;
      pending_space = false;
      if (kept == kMaxLabelCodePoints) {
        break;
      }
    }
    base::WriteUnicodeCharacter(c, &out);
    ++kept;
  }
  // The joined label is cut, so it may end in the joining space.
  if (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  if (out.empty()) {
    return std::nullopt;
  }
  return out;
}

SurfaceKind ParseSurfaceKind(std::string_view surface) {
  if (surface == "in_window") {
    return SurfaceKind::kInWindow;
  }
  if (surface == "own_window") {
    return SurfaceKind::kOwnWindow;
  }
  return SurfaceKind::kAuto;
}

std::string DefaultLaneLabel(std::string_view lane) {
  return base::StartsWith(lane, "magician-chat-") ? "Chat" : "Task";
}

std::u16string GroupTitle(std::string_view label, GroupMark mark) {
  std::u16string suffix;
  switch (mark) {
    case GroupMark::kNone:
      break;
    case GroupMark::kWaiting:
      suffix = u" \u23F8";  // ⏸
      break;
    case GroupMark::kDone:
      suffix = u" \u2713";  // ✓
      break;
  }
  // The mark and its space come first.
  const size_t room = kMaxTitleUnits - 2 - suffix.size();
  std::u16string text = CollapseJsSpaces(base::UTF8ToUTF16(label));
  if (text.empty()) {
    text = u"Task";
  }
  if (text.size() > room) {
    std::u16string cut = text.substr(0, room - 1);
    // Never leave half a surrogate pair.
    if (CBU16_IS_LEAD(cut.back())) {
      cut.pop_back();
    }
    const size_t space = cut.rfind(u' ');
    if (space != std::u16string::npos && space * 2 > room) {
      cut.resize(space);
    }
    while (!cut.empty() &&
           (IsJsSpace(cut.back()) || cut.back() == u',' || cut.back() == u';' ||
            cut.back() == u':' || cut.back() == u'.' || cut.back() == u'-')) {
      cut.pop_back();
    }
    text = cut + kEllipsis;
  }
  return std::u16string(1, kMark) + u" " + text + suffix;
}

size_t GroupColorIndex(std::string_view lane) {
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < lane.size(); ++i) {
    base_icu::UChar32 c = 0;
    if (!base::ReadUnicodeCharacter(lane, &i, &c)) {
      c = 0xFFFD;
    }
    // Math.imul's 32-bit product, as unsigned arithmetic.
    hash = (hash ^ static_cast<uint32_t>(c)) * 16777619u;
  }
  return hash % kGroupColorNames.size();
}

}  // namespace magican::automation
