// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_HOST_SPEECH_MAC_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_HOST_SPEECH_MAC_H_

#include <vector>

#include "base/memory/ref_counted.h"
#include "chrome/browser/magican/helpers/host_speech_protocol.h"
#include "chrome/browser/magican/helpers/socket.h"

namespace magican::helpers {

class SwiftSpeechJob;

// One active operation per slot. Cancel detaches the old worker, which
// keeps its private files until its child exits.
class HostSpeechSession {
 public:
  HostSpeechSession();
  ~HostSpeechSession();

  bool CanStart();
  bool Start(HostSpeechOperation operation, SpeechFiles files);
  Message Poll(int id);
  void Cancel();

 private:
  void PruneRetiredJobs();

  scoped_refptr<SwiftSpeechJob> job_;
  std::vector<scoped_refptr<SwiftSpeechJob>> retired_;
  base::ScopedFD cancel_write_;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_HOST_SPEECH_MAC_H_
