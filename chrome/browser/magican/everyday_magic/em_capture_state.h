// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_CAPTURE_STATE_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_CAPTURE_STATE_H_

#include <string_view>

namespace magican::em {

// What the Ear is doing on one tab, for the composer's capture strip. It is
// derived from the Ear helper's own state; nothing here records or decides.
enum class TabCaptureState {
  // Not listening: stopped, or the Everyday Magic gate is off.
  kStopped,
  // Listening on a tab that is not the window's active tab.
  kRecording,
  // Listening on the window's active tab, the one the person is looking at.
  kOwnTab,
  // The person paused the Ear on this document.
  kPaused,
};

// A pause wins over everything: a paused document is not listening, but the
// strip must say it is paused rather than stopped.
constexpr TabCaptureState DeriveTabCaptureState(bool listening,
                                                bool paused,
                                                bool active_tab) {
  if (paused) {
    return TabCaptureState::kPaused;
  }
  if (!listening) {
    return TabCaptureState::kStopped;
  }
  return active_tab ? TabCaptureState::kOwnTab : TabCaptureState::kRecording;
}

// The scope copy shown on the capture strip for `state`. Microphone-only Ear
// listening on the active tab must never claim "this tab's audio only";
// that copy is reserved for an active tab-audio capture session.
inline constexpr std::u16string_view TabCaptureScopeLabel(
    TabCaptureState state,
    bool tab_audio_capturing) {
  switch (state) {
    case TabCaptureState::kStopped:
      return u"";
    case TabCaptureState::kRecording:
      return u"another tab";
    case TabCaptureState::kOwnTab:
      return tab_audio_capturing ? u"this tab's audio only"
                                 : u"microphone on this tab";
    case TabCaptureState::kPaused:
      return tab_audio_capturing ? u"this tab's audio paused"
                                 : u"microphone paused on this tab";
  }
  return u"";
}

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_CAPTURE_STATE_H_
