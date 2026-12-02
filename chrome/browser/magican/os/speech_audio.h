// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_SPEECH_AUDIO_H_
#define CHROME_BROWSER_MAGICAN_OS_SPEECH_AUDIO_H_

#include <cstddef>
#include <cstdint>
#include <memory>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "chrome/browser/magican/os/os_capability.h"

namespace magican::os {

class SpeechAudio {
 public:
  virtual ~SpeechAudio() = default;
  virtual OsAvailability Availability() const;

  class VoiceRuntime {
   public:
    virtual ~VoiceRuntime() = default;
    virtual bool Submit(base::span<const uint8_t> command) = 0;
    virtual size_t TakeEvent(base::span<uint8_t> buffer) = 0;
  };

  // Resolve the bundled child. The caller builds its admitted command and
  // uses its existing runner.
  virtual OsResult<base::FilePath> SpeechExecutable() const;
  // Allocates a runtime handle. It opens no device until a later admitted
  // voice command. Use on the existing authenticated helper worker.
  virtual OsResult<std::unique_ptr<VoiceRuntime>> CreateVoiceRuntime() const;
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_SPEECH_AUDIO_H_
