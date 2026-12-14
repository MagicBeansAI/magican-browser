// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_BOOTSTRAP_CHANNEL_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_BOOTSTRAP_CHANNEL_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/time/time.h"

namespace magican::apps_owner {

// This channel uses the existing bootstrap wire: big-endian u32 length and a
// closed JSON message. Verify the live runtime and its static code before
// sending readiness or accepting any bootstrap material.
bool VerifySignedMagicianSocketPeer(int socket);
std::optional<std::string> ReadAndroidBootstrapFrame(int socket,
                                                     base::TimeTicks deadline);
bool WriteAndroidBootstrapFrame(int socket,
                                std::string_view payload,
                                base::TimeTicks deadline);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_BOOTSTRAP_CHANNEL_H_
