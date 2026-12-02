// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_HOST_IMESSAGE_QUERY_H_
#define CHROME_BROWSER_MAGICAN_HOST_HOST_IMESSAGE_QUERY_H_

#include <string_view>

#include "chrome/browser/magican/host/native_route_reply.h"
#include "chrome/browser/magican/os/local_data.h"

namespace magican::host {

const os::LocalData& BrowserMessagesData();

// The gateway has already required both per-launch tokens.
RouteReply RunMessagesQuery(std::string_view body, int wake_fd);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_HOST_IMESSAGE_QUERY_H_
