// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_HOST_SPEECH_MAC_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_HOST_SPEECH_MAC_H_

#include "base/memory/ref_counted.h"
#include "chrome/browser/magican/helpers/host_speech_protocol.h"
#include "chrome/browser/magican/helpers/socket.h"

namespace magican::helpers {

class SwiftSpeechJob;

// One connection-local operation, including while it is cancelling. The
// operation runs away from both the helper socket reader and AppKit thread.
class HostSpeechSession {
 public:
  HostSpeechSession();
  ~HostSpeechSession();

  bool CanStart();
  bool Start(HostSpeechOperation operation, SpeechFiles files);
  Message Poll(int id);
  void Cancel();

 private:
  scoped_refptr<SwiftSpeechJob> job_;
  base::ScopedFD cancel_write_;
  bool cancelling_ = false;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_HOST_SPEECH_MAC_H_
