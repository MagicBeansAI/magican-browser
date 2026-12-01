// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_HOST_GROUP4_H_
#define CHROME_BROWSER_MAGICAN_HOST_HOST_GROUP4_H_

#include <optional>
#include <string_view>

#include "base/files/file_path.h"
#include "chrome/browser/magican/host/native_route_reply.h"

namespace magican::host {

bool IsLegacyAxActionName(std::string_view action);

// Discovery for the shared legacy CuaDriver daemon and its status probe.
std::optional<base::FilePath> ResolveHostCuaDriver();

// The legacy AX path uses the shared CuaDriver daemon. The typed Apps owner
// has its own approval, signed receipts, and private daemon.
std::optional<RouteReply> ReplyForHostGroup4(std::string_view method,
                                             std::string_view path,
                                             std::string_view body,
                                             int wake_fd = -1);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_HOST_GROUP4_H_
