// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_HELPER_PERMISSIONS_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_HELPER_PERMISSIONS_H_

#include "base/values.h"

namespace magican::helpers {

// A browser-local snapshot of the connected helper's status-only preflights.
// Reads return an empty dictionary when no authenticated helper is current.
base::DictValue ReadHelperPermissions();
void UpdateHelperPermissions(const base::DictValue& status);
void ClearHelperPermissions();

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_HELPER_PERMISSIONS_H_
