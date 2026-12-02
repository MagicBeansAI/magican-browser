// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/common/magican_features.h"

namespace chrome::features {

BASE_FEATURE(kMagicanPhase3,
             "MagicanPhase3",
             base::FEATURE_DISABLED_BY_DEFAULT);

BASE_FEATURE(kMagicanRetireDesktop,
             "MagicanRetireDesktop",
             base::FEATURE_DISABLED_BY_DEFAULT);

}  // namespace chrome::features
