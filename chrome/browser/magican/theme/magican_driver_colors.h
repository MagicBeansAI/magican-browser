// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_THEME_MAGICAN_DRIVER_COLORS_H_
#define CHROME_BROWSER_MAGICAN_THEME_MAGICAN_DRIVER_COLORS_H_

#include <array>

#include "third_party/skia/include/core/SkColor.h"

namespace magican::theme {

// The six driver colours (design-language.html, "Driver colors", in the
// magician repo's docs/plans/magican-browser/designs/). Each marks one kind
// of actor or state, in the frame and in overlays only. Theme colours never
// use these hues: a frame colour near one yields to neutral
// (magican_frame_palette.h). The mixer serves them as kColorMagicanDriver*
// (chrome/browser/ui/color/magican_color_mixer.cc).
//
// `hue` is the design value: the mark colour in both modes (cursor,
// spotlight, halo, lane ring). The chip's label and dot never use it
// directly, because a 10px label in the hue is under 4.5:1 on some dark
// frames.
// `light_foreground` is the hue mixed 58% with black, for the chip label and
// dot on a light frame. `light_background` is the hue mixed 20% with white.
// `dark_foreground` is the hue mixed with white (17-42%, the least that
// clears 4.6:1), for the chip label and dot on a dark frame.
// `dark_background` is the hue at the design's dim alpha (14-16%), composited
// over the tab.
// Every label is at least 4.5:1 on its fill: on a light frame against the
// opaque fill, on a dark frame against the fill over every dark frame and
// toolbar colour in the baked table and over #3c3c3c
// (magican_frame_palette_unittest.cc).
struct DriverSwatch {
  SkColor hue;
  SkColor light_foreground;
  SkColor light_background;
  SkColor dark_foreground;
  SkColor dark_background;
};

// You hold the wheel.
inline constexpr DriverSwatch kDriverYou = {
    SkColorSetRGB(0x22, 0xc5, 0x8b), SkColorSetRGB(0x14, 0x72, 0x51),
    SkColorSetRGB(0xd3, 0xf3, 0xe8), SkColorSetRGB(0x53, 0xd2, 0xa5),
    SkColorSetARGB(0x26, 0x22, 0xc5, 0x8b)};
// Magican or a crew agent is acting.
inline constexpr DriverSwatch kDriverAgent = {
    SkColorSetRGB(0x8f, 0x72, 0xff), SkColorSetRGB(0x53, 0x42, 0x94),
    SkColorSetRGB(0xe9, 0xe3, 0xff), SkColorSetRGB(0xbe, 0xad, 0xff),
    SkColorSetARGB(0x29, 0x8f, 0x72, 0xff)};
// Paused and waiting for you. The only amber in the frame.
inline constexpr DriverSwatch kDriverNeedsYou = {
    SkColorSetRGB(0xf5, 0xa5, 0x24), SkColorSetRGB(0x8e, 0x60, 0x15),
    SkColorSetRGB(0xfd, 0xed, 0xd3), SkColorSetRGB(0xf7, 0xb4, 0x49),
    SkColorSetARGB(0x26, 0xf5, 0xa5, 0x24)};
// Finished, in Results.
inline constexpr DriverSwatch kDriverDone = {
    SkColorSetRGB(0x5a, 0xa9, 0xff), SkColorSetRGB(0x34, 0x62, 0x94),
    SkColorSetRGB(0xde, 0xee, 0xff), SkColorSetRGB(0x88, 0xc1, 0xff),
    SkColorSetARGB(0x26, 0x5a, 0xa9, 0xff)};
// Another device or person.
inline constexpr DriverSwatch kDriverPeer = {
    SkColorSetRGB(0xff, 0x6b, 0x6b), SkColorSetRGB(0x94, 0x3e, 0x3e),
    SkColorSetRGB(0xff, 0xe1, 0xe1), SkColorSetRGB(0xff, 0x9f, 0x9f),
    SkColorSetARGB(0x24, 0xff, 0x6b, 0x6b)};
// Audio or screen capture is live.
inline constexpr DriverSwatch kDriverRec = {
    SkColorSetRGB(0xff, 0x4d, 0x5e), SkColorSetRGB(0x94, 0x2d, 0x37),
    SkColorSetRGB(0xff, 0xdb, 0xdf), SkColorSetRGB(0xff, 0x98, 0xa2),
    SkColorSetARGB(0x26, 0xff, 0x4d, 0x5e)};

// Every swatch, for the contrast check.
inline constexpr std::array<DriverSwatch, 6> kDriverSwatches = {
    kDriverYou,  kDriverAgent, kDriverNeedsYou,
    kDriverDone, kDriverPeer,  kDriverRec};

// Every reserved hue, for the frame-table check.
inline constexpr std::array<SkColor, 6> kDriverHues = {
    kDriverYou.hue,  kDriverAgent.hue, kDriverNeedsYou.hue,
    kDriverDone.hue, kDriverPeer.hue,  kDriverRec.hue};

}  // namespace magican::theme

#endif  // CHROME_BROWSER_MAGICAN_THEME_MAGICAN_DRIVER_COLORS_H_
