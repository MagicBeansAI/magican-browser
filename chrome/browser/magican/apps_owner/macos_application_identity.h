// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_APPLICATION_IDENTITY_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_APPLICATION_IDENTITY_H_

#include <optional>
#include <string>
#include <string_view>

namespace magican::apps_owner {

// Resolve the bundle by its identifier or exact running process, then hash
// the frozen Desktop identity transcript. A caller never supplies a path.
std::optional<std::string> ReadMacosApplicationIdentity(
    std::string_view bundle_id,
    std::optional<int> process_id);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_APPLICATION_IDENTITY_H_
