// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_SPEECH_AUDIO_MAC_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_SPEECH_AUDIO_MAC_H_

#include "chrome/browser/magican/os/speech_audio.h"

namespace magican::helpers {

// The signed accessory owns the local stream runtime and finds its speech
// child beside the bundle executable. The authenticated workers own launch.
const os::SpeechAudio& HelperSpeechAudio();

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_SPEECH_AUDIO_MAC_H_
