// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_VOICE_MAC_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_VOICE_MAC_H_

#include <memory>
#include <optional>

#include "base/functional/callback.h"
#include "chrome/browser/magican/helpers/wire.h"

namespace magican::helpers {

using VoiceEventCallback = base::RepeatingCallback<void(Message)>;

// Lives on the authenticated helper worker. Opening a lease never opens a
// device or requests a grant. Dropping it stops and joins the Rust runtime.
class VoiceSession {
 public:
  virtual ~VoiceSession() = default;
  static std::unique_ptr<VoiceSession> Create(VoiceEventCallback emit);
  virtual Message Handle(const Message& request) = 0;
  virtual std::optional<Message> TakeEvent() = 0;
  virtual bool active() const = 0;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_VOICE_MAC_H_
