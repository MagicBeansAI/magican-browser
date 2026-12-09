// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AI_OVERRIDES_AI_OVERRIDES_H_
#define CHROME_BROWSER_MAGICAN_AI_OVERRIDES_AI_OVERRIDES_H_

#include <vector>

#include "base/feature_list.h"

namespace magican {

// Chromium AI context-menu features Magican keeps off. Registered as extra
// feature overrides after the command line, so --enable-features still wins
// and a field trial cannot turn the items back on.
std::vector<base::FeatureList::FeatureOverrideInfo> ChromiumAiFeatureOverrides();

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_AI_OVERRIDES_AI_OVERRIDES_H_
