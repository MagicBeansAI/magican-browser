// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/capture_rules_linux.h"

#include <stdint.h>

#include <algorithm>
#include <array>
#include <vector>

#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"

namespace magican::os {

std::optional<PixelRect> ParseCaptureRegion(std::string_view region) {
  const std::vector<std::string_view> parts = base::SplitStringPiece(
      region, ",", base::TRIM_WHITESPACE, base::SPLIT_WANT_ALL);
  if (parts.size() != 4) {
    return std::nullopt;
  }
  std::array<int, 4> numbers = {};
  for (size_t i = 0; i < parts.size(); ++i) {
    if (!base::StringToInt(parts[i], &numbers[i])) {
      return std::nullopt;
    }
  }
  if (numbers[2] <= 0 || numbers[3] <= 0) {
    return std::nullopt;
  }
  return PixelRect{numbers[0], numbers[1], numbers[2], numbers[3]};
}

std::optional<PixelRect> CropForRegion(int origin_x,
                                       int origin_y,
                                       int width,
                                       int height,
                                       const std::optional<PixelRect>& region) {
  if (width <= 0 || height <= 0) {
    return std::nullopt;
  }
  if (!region) {
    return PixelRect{0, 0, width, height};
  }
  // 64-bit throughout: the route admits any int, so x + w may overflow int.
  const int64_t left =
      std::max<int64_t>(0, static_cast<int64_t>(region->x) - origin_x);
  const int64_t top =
      std::max<int64_t>(0, static_cast<int64_t>(region->y) - origin_y);
  const int64_t right = std::min<int64_t>(
      width, static_cast<int64_t>(region->x) + region->width - origin_x);
  const int64_t bottom = std::min<int64_t>(
      height, static_cast<int64_t>(region->y) + region->height - origin_y);
  if (left >= right || top >= bottom) {
    return std::nullopt;
  }
  // Every value now lies within [0, width] or [0, height], so it fits int.
  return PixelRect{static_cast<int>(left), static_cast<int>(top),
                   static_cast<int>(right - left),
                   static_cast<int>(bottom - top)};
}

std::optional<size_t> DisplaySourceIndex(int display, size_t count) {
  if (display < 1 || static_cast<size_t>(display) > count) {
    return std::nullopt;
  }
  return static_cast<size_t>(display) - 1;
}

}  // namespace magican::os
