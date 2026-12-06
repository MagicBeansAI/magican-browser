// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_VOICE_GESTURE_MAC_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_VOICE_GESTURE_MAC_H_

#include <CoreGraphics/CoreGraphics.h>

#include <memory>

#include "base/apple/scoped_cftyperef.h"
#include "base/functional/callback.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/helpers/assist_tap.h"
#include "chrome/browser/magican/helpers/voice_broker.h"

namespace magican::helpers {

// Main-thread, configured left or right Option hold. Key events only cancel
// a candidate. The callback sees hold, release or cancel, never raw key data.
class VoiceGestureTap {
 public:
  // `assist_enabled` is false until this process owns the host gateway.
  // A process that started while Desktop owned it does not grow a second tap.
  static std::unique_ptr<VoiceGestureTap> Create(
      bool right_option,
      bool assist_enabled,
      base::RepeatingCallback<void(VoiceGesture)> emit,
      base::RepeatingCallback<void(AssistOpen)> assist);
  ~VoiceGestureTap();

  bool IsActive() const;
  void SetRecording(bool recording);
  // Turns assist on for a left-Option tap. Right Option stays voice-only.
  void EnableAssist();

 private:
  VoiceGestureTap(bool right_option,
                  bool assist_enabled,
                  base::RepeatingCallback<void(VoiceGesture)> emit,
                  base::RepeatingCallback<void(AssistOpen)> assist);
  static CGEventRef Event(CGEventTapProxy proxy,
                          CGEventType type,
                          CGEventRef event,
                          void* context);
  void HandleEvent(CGEventType type, CGEventRef event);
  void Apply(const AssistTapResult& result);
  void OnHold();
  void OnMenu();
  void Cancel();

  const bool right_option_;
  base::RepeatingCallback<void(VoiceGesture)> emit_;
  base::RepeatingCallback<void(AssistOpen)> assist_emit_;
  AssistTapRecognizer assist_;
  AssistMenuScheduler menu_schedule_;
  base::apple::ScopedCFTypeRef<CFMachPortRef> tap_;
  base::apple::ScopedCFTypeRef<CFRunLoopSourceRef> source_;
  base::OneShotTimer hold_;
  base::OneShotTimer menu_;
  bool down_ = false;
  bool recording_ = false;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_VOICE_GESTURE_MAC_H_
