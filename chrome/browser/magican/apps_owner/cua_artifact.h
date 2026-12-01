// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_CUA_ARTIFACT_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_CUA_ARTIFACT_H_

#include <string_view>

#include "base/files/file_path.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"

namespace magican::apps_owner {

struct VerifiedCuaArtifact {
  base::FilePath executable;
  base::FilePath artifact;
};

// Reproduce the legacy v3 digest over the whole staged artifact, the exact
// executable path and its file identity. No user-controlled path outside
// the owner's private staging root reaches this verifier or a process launch.
base::expected<VerifiedCuaArtifact, StoreError> VerifyCuaArtifact(
    const OwnerStore& owner,
    const base::FilePath& executable,
    std::string_view expected_digest);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_CUA_ARTIFACT_H_
