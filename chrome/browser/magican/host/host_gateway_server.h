// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_HOST_GATEWAY_SERVER_H_
#define CHROME_BROWSER_MAGICAN_HOST_HOST_GATEWAY_SERVER_H_

#include <stdint.h>

#include "base/files/scoped_file.h"

namespace magican::host {

inline constexpr char kHostGatewayBindHost[] = "127.0.0.1";
inline constexpr uint16_t kHostGatewayPort = 3017;

// Resolves ownership and starts the listener on the ThreadPool. Close the
// returned handle to wake the acceptor and every connection, including on quit.
base::ScopedFD StartHostGateway();

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_HOST_GATEWAY_SERVER_H_
