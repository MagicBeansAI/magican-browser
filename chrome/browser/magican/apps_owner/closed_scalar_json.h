// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_CLOSED_SCALAR_JSON_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_CLOSED_SCALAR_JSON_H_

#include <string_view>

#include "base/containers/span.h"

namespace magican::apps_owner {

// After the caller validates the JSON grammar, preserve the original scalar
// tokens for integer parsing and reject duplicate or unknown fields. Missing
// names leave their corresponding, initially empty output views untouched.
bool ReadClosedScalarTokens(std::string_view valid_json,
                            base::span<const std::string_view> names,
                            base::span<std::string_view> fields);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_CLOSED_SCALAR_JSON_H_
