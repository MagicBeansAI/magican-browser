// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_APP_UPDATE_KEY_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_APP_UPDATE_KEY_H_

#include <stdint.h>

#include <array>

namespace magican::runtime {

// Release inputs. An empty URL or a zero key disables app updates.
inline constexpr char kAppUpdateFeedUrl[] = "";
inline constexpr char kAppUpdateDmgBaseUrl[] = "";
inline constexpr std::array<uint8_t, 32> kAppUpdatePublicKey = {};

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_APP_UPDATE_KEY_H_
