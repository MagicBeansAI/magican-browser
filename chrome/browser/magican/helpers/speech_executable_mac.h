// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_SPEECH_EXECUTABLE_MAC_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_SPEECH_EXECUTABLE_MAC_H_

#import <Foundation/Foundation.h>

namespace magican::helpers {

inline NSURL* SpeechExecutable() {
  return [NSBundle.mainBundle.executableURL.URLByDeletingLastPathComponent
      URLByAppendingPathComponent:@"magician-macos-speech-helper.bin"];
}

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_SPEECH_EXECUTABLE_MAC_H_
