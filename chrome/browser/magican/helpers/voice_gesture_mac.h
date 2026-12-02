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
#include "chrome/browser/magican/helpers/voice_broker.h"

namespace magican::helpers {

// Main-thread, configured left or right Option hold. Key events only cancel
// a candidate. The callback sees hold, release or cancel, never raw key data.
class VoiceGestureTap {
 public:
  static std::unique_ptr<VoiceGestureTap> Create(
      bool right_option,
      base::RepeatingCallback<void(VoiceGesture)> emit);
  ~VoiceGestureTap();

  bool IsActive() const;
  void SetRecording(bool recording);

 private:
  VoiceGestureTap(bool right_option,
                  base::RepeatingCallback<void(VoiceGesture)> emit);
  static CGEventRef Event(CGEventTapProxy proxy,
                          CGEventType type,
                          CGEventRef event,
                          void* context);
  void HandleEvent(CGEventType type, CGEventRef event);
  void OnHold();
  void Cancel();

  const bool right_option_;
  base::RepeatingCallback<void(VoiceGesture)> emit_;
  base::apple::ScopedCFTypeRef<CFMachPortRef> tap_;
  base::apple::ScopedCFTypeRef<CFRunLoopSourceRef> source_;
  base::OneShotTimer hold_;
  bool down_ = false;
  bool engaged_ = false;
  bool recording_ = false;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_VOICE_GESTURE_MAC_H_
