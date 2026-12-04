// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_SPEECH_MAC_H_
#define CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_SPEECH_MAC_H_

#include <memory>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/values.h"

namespace content {
class WebContents;
}

namespace magican::welcome {

// One speech owner for the packaged Welcome document. A target is the
// currently mounted composer. Only that target can receive the transcript.
class WelcomeSpeech {
 public:
  using Emit = base::RepeatingCallback<void(base::DictValue)>;

  WelcomeSpeech(content::WebContents* contents, Emit emit);
  ~WelcomeSpeech();

  void Attach(std::string target_id);
  void Detach(std::string_view target_id);
  // The WebUI handler checks transient activation before calling Start.
  bool Start(std::string_view target_id);
  void Release(std::string_view target_id, std::string_view capture_id);
  void Cancel(std::string_view target_id, std::string_view capture_id);

  // Playback has a separate document-local target and never opens the mic.
  // The WebUI consumes a user gesture before enabling this target.
  bool EnablePreview(std::string target_id);
  bool PlayPreview(std::string_view target_id,
                   std::string request_id,
                   std::string_view text,
                   std::string_view voice_id);
  void StopPreview(std::string_view target_id, std::string_view request_id);
  void DisablePreview(std::string_view target_id);

 private:
  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace magican::welcome

#endif  // CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_SPEECH_MAC_H_
