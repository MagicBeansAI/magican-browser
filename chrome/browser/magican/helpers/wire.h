// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_WIRE_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_WIRE_H_

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "base/values.h"

namespace magican::helpers {

inline constexpr int kProtocolVersion = 1;
inline constexpr size_t kMaxFrameBytes = 64 * 1024;
inline constexpr size_t kVoiceNoteChunkBytes = 24 * 1024;
inline constexpr size_t kMaxVoiceNoteBytes = 120 * 24000 * 2 + 1024;
inline constexpr char kHelperSigningId[] =
    "ai.magicbeans.magican.desktop-helper";
inline constexpr char kHelperBundleName[] = "Magican Desktop Helper.app";
inline constexpr char kEnableHelperSwitch[] = "magican-desktop-helper";
inline constexpr char kSurfaceSwitch[] = "magican-desktop-helper-window";
inline constexpr char kHelperServerOriginSwitch[] =
    "magican-desktop-helper-server-origin";
inline constexpr char kHelperAttentionURLSwitch[] =
    "magican-desktop-helper-attention-url";
inline constexpr char kVoiceDutySwitch[] = "magican-desktop-helper-voice";
inline constexpr char kWakePhraseSwitch[] =
    "magican-desktop-helper-wake-phrase";
inline constexpr char kRightOptionSwitch[] =
    "magican-desktop-helper-right-option";
inline constexpr char kSocketSwitch[] = "magican-helper-socket";
inline constexpr char kBrowserPidSwitch[] = "magican-helper-browser-pid";

struct Message {
  enum class Kind { kRequest, kResult, kError, kEvent };
  Kind kind;
  int id;
  std::string name;
  base::DictValue payload;
};

// The frame passed to Decode excludes the NUL. Encode includes it.
std::optional<Message> Decode(std::string_view frame);
std::optional<std::string> Encode(const Message& message);

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_WIRE_H_
