// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_group4.h"

namespace magican::host {

std::optional<base::FilePath> ResolveHostCuaDriver() {
  return std::nullopt;
}

std::optional<RouteReply> ReplyForHostGroup4(std::string_view,
                                             std::string_view,
                                             std::string_view,
                                             int) {
  return std::nullopt;
}

}  // namespace magican::host
