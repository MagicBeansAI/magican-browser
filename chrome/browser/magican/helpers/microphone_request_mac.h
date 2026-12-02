// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_MICROPHONE_REQUEST_MAC_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_MICROPHONE_REQUEST_MAC_H_

namespace magican::helpers {

using MicrophoneRequestReply = void (^)(bool granted);

// Use only after the signed voice handler admits the request and its lease.
// AVFoundation calls the reply off the AppKit UI path.
void RequestMicrophoneAccess(MicrophoneRequestReply reply);

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_MICROPHONE_REQUEST_MAC_H_
