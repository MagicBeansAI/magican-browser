// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_CUA_ARTIFACT_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_CUA_ARTIFACT_H_

#include <stdint.h>

#include <string>
#include <string_view>

#include "base/containers/span.h"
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

struct StagedCuaArtifact {
  base::FilePath executable;
  std::string digest;
};

// Copy the exact native Settings selection into the private, content-addressed
// staging directory. The stored digest additionally binds its on-disk identity.
base::expected<StagedCuaArtifact, StoreError> StageCuaArtifact(
    const OwnerStore& owner,
    const base::FilePath& source);

namespace internal {

struct CuaExecutableIdentity {
  uint64_t device;
  uint64_t inode;
  uint32_t mode;
  uint32_t owner;
  uint32_t group;
};

struct CuaArtifactFixtureEntry {
  std::string_view relative_path;
  uint32_t mode;
  std::string_view contents;
};

// Exercise the same transcript as the verifier with fixed filesystem metadata.
std::string BoundCuaArtifactDigestForTesting(
    std::string_view canonical_path,
    std::string_view executable,
    const CuaExecutableIdentity& identity,
    base::span<const CuaArtifactFixtureEntry> entries);

}  // namespace internal

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_CUA_ARTIFACT_H_
