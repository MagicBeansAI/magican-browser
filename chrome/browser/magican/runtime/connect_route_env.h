// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_CONNECT_ROUTE_ENV_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_CONNECT_ROUTE_ENV_H_

#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "chrome/browser/magican/runtime/connect_route.h"

namespace base {
class FilePath;
}

namespace magican::runtime {

// Private to the runtime core. Read literal entries with the same parser and
// checked-file opener as the environment editor. Only the named keys return.
base::expected<std::map<std::string, std::string>, std::string>
ReadConnectRouteEnv(const base::FilePath& root);

base::expected<ConnectRouteCommit, std::string> PrepareConnectRouteEnv(
    const base::FilePath& root,
    std::string_view backend,
    const std::optional<std::string>& remote);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONNECT_ROUTE_ENV_H_
