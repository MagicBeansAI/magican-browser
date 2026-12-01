// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_NATIVE_ROUTE_REPLY_H_
#define CHROME_BROWSER_MAGICAN_HOST_NATIVE_ROUTE_REPLY_H_

#include <optional>
#include <string>

namespace magican::host {

struct RouteReply {
  int status = 200;
  std::string reason = "OK";
  std::string body;
  std::optional<unsigned> retry_after_seconds = std::nullopt;
};

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_NATIVE_ROUTE_REPLY_H_
