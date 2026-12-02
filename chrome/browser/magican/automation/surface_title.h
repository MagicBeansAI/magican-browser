// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_SURFACE_TITLE_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_SURFACE_TITLE_H_

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

// The name and colour of a lane's task tab group, ported from the extension
// (magicutor/extension/automation_surface.js:19-70) and the proxy's label
// rule (magicutor/src/server/cdp_proxy.rs:62, :103-110). Contract v1 §4.1.
namespace magican::automation {

// Where a lane's tabs open (contract v1 §4.1, automation_surface.js:1-17).
enum class SurfaceKind {
  // A group in the owner's window, else a window of its own with a group.
  kAuto,
  // The same as kAuto (the extension treated them alike).
  kInWindow,
  // A window of its own, no group.
  kOwnWindow,
};

// grantLane's `surface`: anything unknown counts as kAuto (spec A5).
SurfaceKind ParseSurfaceKind(std::string_view surface);

// The status mark a group title carries (automation_surface.js:22).
enum class GroupMark {
  kNone,
  // ⏸: the run waits for the owner.
  kWaiting,
  // ✓: the run is done.
  kDone,
};

// A label as Magican.grantLane accepts it: runs of Unicode whitespace become
// one space, the ends are trimmed, and at most 80 code points are kept.
// Nullopt when nothing is left.
std::optional<std::string> NormalizeLaneLabel(std::string_view label);

// "Chat" for magician-chat-* lanes, "Task" otherwise (:51-53).
std::string DefaultLaneLabel(std::string_view lane);

// "✱ <label>[ ⏸|✓]", at most 28 UTF-16 units: a long label is cut at a word
// boundary past its middle, or mid-word, and ends in "…" (:60-70). An empty
// label is "Task". Unlike the extension, the cut never splits a surrogate
// pair.
std::u16string GroupTitle(std::string_view label, GroupMark mark);

// Task group colours. Driver hues are reserved in the frame
// (design-language.html, theme rule 3), so blue, red, yellow, green, purple
// and orange (13 degrees from amber) are out. This drops the extension's
// nine-colour order (:23). Index with GroupColorIndex.
inline constexpr std::array<std::string_view, 3> kGroupColorNames = {
    "grey", "cyan", "pink"};

// 32-bit FNV-1a over the lane's code points, as the extension hashed them
// (:45-49), modulo the colour count.
size_t GroupColorIndex(std::string_view lane);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_SURFACE_TITLE_H_
