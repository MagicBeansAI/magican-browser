// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/common/magican_features.h"

namespace chrome::features {

// The name of each is the identifier without the leading k (MagicanPhase3,
// MagicanNativeAutomation), as --disable-features expects.
BASE_FEATURE(kMagicanPhase3, base::FEATURE_ENABLED_BY_DEFAULT);

BASE_FEATURE(kMagicanNativeAutomation, base::FEATURE_ENABLED_BY_DEFAULT);

}  // namespace chrome::features
