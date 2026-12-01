// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EDGE_EDGE_NATIVE_PLATFORM_H_
#define CHROME_BROWSER_MAGICAN_EDGE_EDGE_NATIVE_PLATFORM_H_

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "url/gurl.h"

namespace magican::edge {

class EdgeBrowserPlatform;

std::unique_ptr<EdgeBrowserPlatform> CreateNativeEdgeBrowserPlatform();

// Blocking read of the same effective engine URL used by trusted Settings.
std::optional<GURL> ReadSelectedSettingsEngine();

// Decode the bounded CuaDriver list-tools output using the Edge operation
// grammar. The browser publishes this inventory only when the daemon is live.
std::vector<std::string> ParseEdgeCuaInventory(std::string_view output);

}  // namespace magican::edge

#endif  // CHROME_BROWSER_MAGICAN_EDGE_EDGE_NATIVE_PLATFORM_H_
