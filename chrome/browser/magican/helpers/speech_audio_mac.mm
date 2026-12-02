// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/speech_audio_mac.h"

#import <Foundation/Foundation.h>

#include "base/apple/foundation_util.h"
#include "base/no_destructor.h"

#if defined(MAGICAN_HELPER_HAS_VOICE)
extern "C" {
struct VoiceRuntime;
VoiceRuntime* magican_voice_create();
int magican_voice_submit(VoiceRuntime*, const uint8_t*, size_t);
size_t magican_voice_take_event(VoiceRuntime*, uint8_t*, size_t);
void magican_voice_destroy(VoiceRuntime*);
}
#endif

namespace magican::helpers {
namespace {

#if defined(MAGICAN_HELPER_HAS_VOICE)
class RustVoiceRuntime final : public os::SpeechAudio::VoiceRuntime {
 public:
  explicit RustVoiceRuntime(::VoiceRuntime* runtime)
      : runtime_(runtime, &magican_voice_destroy) {}

  bool Submit(base::span<const uint8_t> command) override {
    return magican_voice_submit(runtime_.get(), command.data(),
                                command.size()) == 0;
  }

  size_t TakeEvent(base::span<uint8_t> buffer) override {
    return magican_voice_take_event(runtime_.get(), buffer.data(),
                                    buffer.size());
  }

 private:
  std::unique_ptr<::VoiceRuntime, decltype(&magican_voice_destroy)> runtime_;
};
#endif

class HelperSpeechAudioMac final : public os::SpeechAudio {
 public:
  os::OsAvailability Availability() const override {
    return os::OsAvailability::kSupported;
  }

  os::OsResult<base::FilePath> SpeechExecutable() const override {
    NSURL* executable =
        [NSBundle.mainBundle.executableURL.URLByDeletingLastPathComponent
            URLByAppendingPathComponent:@"magician-macos-speech-helper.bin"
                            isDirectory:NO];
    const auto path = base::apple::NSURLToFilePath(executable);
    if (path.empty()) {
      return base::unexpected(os::OsFailure{os::OsError::kUnavailable, {}});
    }
    return path;
  }

#if defined(MAGICAN_HELPER_HAS_VOICE)
  os::OsResult<std::unique_ptr<VoiceRuntime>> CreateVoiceRuntime()
      const override {
    ::VoiceRuntime* runtime = magican_voice_create();
    if (!runtime) {
      return base::unexpected(os::OsFailure{os::OsError::kUnavailable, {}});
    }
    return std::make_unique<RustVoiceRuntime>(runtime);
  }
#endif
};

}  // namespace

const os::SpeechAudio& HelperSpeechAudio() {
  static const base::NoDestructor<HelperSpeechAudioMac> audio;
  return *audio;
}

}  // namespace magican::helpers
