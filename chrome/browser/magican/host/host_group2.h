// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_HOST_GROUP2_H_
#define CHROME_BROWSER_MAGICAN_HOST_HOST_GROUP2_H_

#include <optional>
#include <string_view>

#include "chrome/browser/magican/host/native_route_reply.h"

namespace magican::host {

// Reports a hard socket error after framing a complete speech request.
bool SpeechClientSocketHasError(int fd);

// Call only after HTTP framing, admission, and the route's checkpoint gate.
std::optional<RouteReply> ReplyForHostGroup2(std::string_view method,
                                             std::string_view path,
                                             std::string_view body,
                                             int wake_fd,
                                             int client_fd);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_HOST_GROUP2_H_
