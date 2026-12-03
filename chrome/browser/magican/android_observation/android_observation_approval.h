// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_ANDROID_OBSERVATION_ANDROID_OBSERVATION_APPROVAL_H_
#define CHROME_BROWSER_MAGICAN_ANDROID_OBSERVATION_ANDROID_OBSERVATION_APPROVAL_H_

#include <stdint.h>

#include <string>

#include "base/files/file_path.h"
#include "base/types/expected.h"

namespace magican::android_observation {

struct ApprovedOwner {
  // The Desktop identity fingerprint Android devices pin.
  std::string identity_fingerprint;
  // The committed owner high-water generation, 0 for an empty store.
  uint64_t owner_generation = 0;
};

// <home>/Library/Application Support/ai.magicbeans.magican.desktop, the
// typed Apps store the browser shares with Desktop.
base::FilePath AppsOwnerAppData(const base::FilePath& home);

// The trusted Settings confirmation of Desktop's Android observation
// approval: the only path that may let Keychain show its own UI, create a
// missing Desktop identity, or reconcile a pending Android authority point.
// Runs only after a user gesture on the browser's approval page. Blocking:
// call on a MayBlock sequence. The error is a fixed sentence for the page.
base::expected<ApprovedOwner, std::string> ApproveAndroidObservation(
    const base::FilePath& app_data);

}  // namespace magican::android_observation

#endif  // CHROME_BROWSER_MAGICAN_ANDROID_OBSERVATION_ANDROID_OBSERVATION_APPROVAL_H_
