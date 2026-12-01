// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_HOST_GROUP3_H_
#define CHROME_BROWSER_MAGICAN_HOST_HOST_GROUP3_H_

#include <optional>
#include <string_view>

#include "chrome/browser/magican/host/native_route_reply.h"

namespace base {
class CommandLine;
}

namespace magican::host {

base::CommandLine MakeReminderCommand(std::string_view title,
                                      std::string_view notes,
                                      std::string_view date);

RouteReply MessagesStatusReply(std::string_view full_disk_access);

// Called only for a fully framed, admitted, checkpoint-enabled request.
std::optional<RouteReply> ReplyForHostGroup3(std::string_view method,
                                             std::string_view path,
                                             std::string_view body,
                                             int wake_fd = -1);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_HOST_GROUP3_H_
