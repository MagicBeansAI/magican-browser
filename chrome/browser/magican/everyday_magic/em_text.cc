// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_text.h"

#include <stdint.h>

#include <algorithm>
#include <string>

#include "base/strings/strcat.h"
#include "base/unguessable_token.h"

namespace magican::em {
namespace {

bool NextScalar(std::string_view& in, uint32_t* scalar, size_t* width) {
  if (in.empty()) {
    return false;
  }
  const auto lead = static_cast<unsigned char>(in[0]);
  size_t need = 1;
  uint32_t value = lead;
  if (lead < 0x80) {
    value = lead;
  } else if ((lead & 0xE0) == 0xC0) {
    need = 2;
    value = lead & 0x1F;
  } else if ((lead & 0xF0) == 0xE0) {
    need = 3;
    value = lead & 0x0F;
  } else if ((lead & 0xF8) == 0xF0) {
    need = 4;
    value = lead & 0x07;
  } else {
    return false;
  }
  if (in.size() < need) {
    return false;
  }
  for (size_t i = 1; i < need; ++i) {
    const auto cont = static_cast<unsigned char>(in[i]);
    if ((cont & 0xC0) != 0x80) {
      return false;
    }
    value = (value << 6) | (cont & 0x3F);
  }
  if ((need == 2 && value < 0x80) || (need == 3 && value < 0x800) ||
      (need == 4 && value < 0x10000) || value > 0x10FFFF ||
      (value >= 0xD800 && value <= 0xDFFF)) {
    return false;
  }
  *scalar = value;
  *width = need;
  in.remove_prefix(need);
  return true;
}

bool IsControl(uint32_t scalar) {
  return scalar < 0x20 || scalar == 0x7F || (scalar >= 0x80 && scalar <= 0x9F);
}

// Breaks that `CleanBreaks::kSpace` turns into a separator. VT and FF stay
// controls and are dropped.
bool IsBreak(uint32_t scalar) {
  return scalar == '\t' || scalar == '\n' || scalar == '\r' || scalar == 0x85 ||
         scalar == 0x2028 || scalar == 0x2029;
}

}  // namespace

std::optional<size_t> ScalarCount(std::string_view utf8) {
  size_t count = 0;
  while (!utf8.empty()) {
    uint32_t scalar = 0;
    size_t width = 0;
    if (!NextScalar(utf8, &scalar, &width)) {
      return std::nullopt;
    }
    ++count;
  }
  return count;
}

bool HasControlScalar(std::string_view utf8) {
  while (!utf8.empty()) {
    uint32_t scalar = 0;
    size_t width = 0;
    if (!NextScalar(utf8, &scalar, &width)) {
      return true;
    }
    if (IsControl(scalar)) {
      return true;
    }
  }
  return false;
}

std::optional<std::string> CleanClip(std::string_view utf8,
                                     size_t max_scalars,
                                     CleanBreaks breaks) {
  std::string out;
  out.reserve(std::min(utf8.size(), max_scalars * 4));
  size_t kept = 0;
  bool started = false;
  bool pending_space = false;
  while (!utf8.empty() && kept < max_scalars) {
    const std::string_view before = utf8;
    uint32_t scalar = 0;
    size_t width = 0;
    if (!NextScalar(utf8, &scalar, &width)) {
      return std::nullopt;
    }
    if (breaks == CleanBreaks::kSpace && IsBreak(scalar)) {
      // A leading break is trimmed. A run collapses to one pending space.
      if (started) {
        pending_space = true;
      }
      continue;
    }
    if (IsControl(scalar)) {
      continue;
    }
    if (pending_space) {
      // The space counts. Leave it out when the next word cannot fit after it,
      // so the clip does not end on that separator.
      if (kept + 1 >= max_scalars) {
        break;
      }
      out.push_back(' ');
      ++kept;
      pending_space = false;
    }
    if (kept >= max_scalars) {
      break;
    }
    out.append(before.substr(0, width));
    ++kept;
    started = true;
  }
  // The unread tail must still be valid UTF-8. A clipped moment is not a
  // place to hide a corrupt byte.
  while (!utf8.empty()) {
    uint32_t scalar = 0;
    size_t width = 0;
    if (!NextScalar(utf8, &scalar, &width)) {
      return std::nullopt;
    }
  }
  return out;
}

bool IsOpaqueId(std::string_view id) {
  if (id.empty() || id.size() > 128) {
    return false;
  }
  return std::ranges::all_of(id, [](char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-';
  });
}

std::string NewOpaqueId(std::string_view prefix) {
  return base::StrCat({prefix, base::UnguessableToken::Create().ToString()});
}

void Wipe(std::string* value) {
  if (!value) {
    return;
  }
  std::ranges::fill(*value, '\0');
  value->clear();
}

}  // namespace magican::em
