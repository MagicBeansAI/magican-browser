// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_CAPTURE_STATE_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_CAPTURE_STATE_H_

#include <cstdint>
#include <string_view>

#include "base/unguessable_token.h"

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

// A recording's token is native-only. A new recording on the same document
// must never inherit a button bound to the previous recording.
struct TabCaptureSnapshot {
  TabCaptureState state = TabCaptureState::kStopped;
  base::UnguessableToken audio_session;

  bool has_audio() const { return !audio_session.is_empty(); }
  bool audio_recording() const {
    return has_audio() && (state == TabCaptureState::kOwnTab ||
                           state == TabCaptureState::kRecording);
  }
  bool operator==(const TabCaptureSnapshot&) const = default;
};

// The custody a capture-strip control pins when it raises, and the check the
// control re-runs before the helper acts on a queued request (for example
// the region picker the supervisor starts). The pinned document must still
// be the active tab's primary frame at its pinned navigation, and the Ear
// capture must be the same instance. The live Workspace authority is an
// independent check because a page-only capture has no audio session token.
constexpr bool CaptureCustodyHolds(bool window_active,
                                   bool same_document,
                                   int64_t navigation_id,
                                   int64_t expected_navigation_id,
                                   bool pending_entry,
                                   const TabCaptureSnapshot& current,
                                   const TabCaptureSnapshot& expected,
                                   bool same_workspace_authority) {
  return window_active && same_document && same_workspace_authority &&
         navigation_id == expected_navigation_id && !pending_entry &&
         current == expected;
}

enum class TabAudioControl { kPause, kResume, kStop };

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

// Only a background tab with a live tab-audio session and a primary frame can
// be resumed or stopped from the capture strip. A page-only pause marker or a
// stopped session has no audio session for the background controls to drive.
constexpr bool IsControllableBackgroundCapture(bool tab_audio_active,
                                               bool has_primary_frame) {
  return tab_audio_active && has_primary_frame;
}

// Scope copy when the strip shows a capture running on another tab in the
// same window.
inline constexpr std::u16string_view BackgroundTabCaptureScopeLabel(
    bool paused) {
  return paused ? u"audio from another tab paused"
                : u"audio from another tab only";
}

// The scope copy shown on the capture strip for `state`. Without an active
// tab-audio session, the Ear helper observes page activity on the document
// (select, linger, finish); that must never be labelled audio or microphone
// capture. "this tab's audio only" is reserved for an active tab-audio
// capture session.
inline constexpr std::u16string_view TabCaptureScopeLabel(
    TabCaptureState state,
    bool tab_audio_capturing) {
  switch (state) {
    case TabCaptureState::kStopped:
      return u"";
    case TabCaptureState::kRecording:
      return BackgroundTabCaptureScopeLabel(/*paused=*/false);
    case TabCaptureState::kOwnTab:
      return tab_audio_capturing ? u"this tab's audio only"
                                 : u"page activity on this tab";
    case TabCaptureState::kPaused:
      return tab_audio_capturing ? u"this tab's audio paused"
                                 : u"page activity paused";
  }
  return u"";
}

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_CAPTURE_STATE_H_
