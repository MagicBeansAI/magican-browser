// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_CLOSED_OBJECT_JSON_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_CLOSED_OBJECT_JSON_H_

#include <optional>
#include <string_view>
#include <vector>

#include "base/containers/span.h"

namespace magican::apps_owner {

// After the caller validates the JSON grammar, preserve the original field
// values for integer parsing and reject duplicate or unknown field names.
// Missing names leave their corresponding, initially empty output views
// untouched.
bool ReadClosedObjectTokens(std::string_view valid_json,
                            base::span<const std::string_view> names,
                            base::span<std::string_view> fields);

// Split a validated array whose elements must all be objects.
std::optional<std::vector<std::string_view>> ReadObjectArrayTokens(
    std::string_view valid_json,
    size_t maximum);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_CLOSED_OBJECT_JSON_H_
