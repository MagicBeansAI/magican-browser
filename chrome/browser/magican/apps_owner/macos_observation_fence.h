// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_OBSERVATION_FENCE_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_OBSERVATION_FENCE_H_

#include "base/values.h"

namespace magican::apps_owner {

struct MacosActionRequest;

bool MacosObservationHasProtectedContent(const base::DictValue& observation);

// Check the approved fence and rebind element targets to this snapshot.
// Drag coordinates are derived from the actual element and window frames.
bool RebindMacosActionToObservation(const base::DictValue& observation,
                                    MacosActionRequest& request);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_OBSERVATION_FENCE_H_
