// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_CAPTURE_RULES_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_CAPTURE_RULES_LINUX_H_

#include <stddef.h>

#include <optional>
#include <string_view>

// Pure geometry behind the Linux Capture::CaptureScreen (P7-linux L7/L8,
// plans/work/out/design-C1impl-p7-linux.md §1). No I/O.
namespace magican::os {

struct PixelRect {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;

  bool operator==(const PixelRect&) const = default;
};

// The host route's region, "x,y,w,h" in desktop pixels, with w and h > 0.
// Whitespace around each number is allowed, as the route allows it.
std::optional<PixelRect> ParseCaptureRegion(std::string_view region);

// The part of a frame to encode. The frame's top-left pixel sits at
// (`origin_x`, `origin_y`) in desktop coordinates and the frame is
// `width` x `height`. Without a region it is the whole frame. A region is
// clipped to the frame, in frame pixels; nullopt when nothing overlaps or
// the frame is empty.
std::optional<PixelRect> CropForRegion(int origin_x,
                                       int origin_y,
                                       int width,
                                       int height,
                                       const std::optional<PixelRect>& region);

// The host's display numbers are 1-based, as macOS `screencapture -D` uses.
// The index into a source list of `count` displays, or nullopt when
// `display` names none of them.
std::optional<size_t> DisplaySourceIndex(int display, size_t count);

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_CAPTURE_RULES_LINUX_H_
