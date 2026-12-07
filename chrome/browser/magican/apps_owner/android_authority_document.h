// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_AUTHORITY_DOCUMENT_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_AUTHORITY_DOCUMENT_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/values.h"
#include "chrome/browser/magican/apps_owner/android_owner_status.h"

namespace magican::apps_owner {

class DesktopIdentityKey;
struct DesktopIdentityMetadata;

// Validate the exact Desktop-store snapshot before recovery or status. An
// empty store and a nonempty store have distinct high-water points. The
// expected generation comes from the independently authenticated anchor.
std::optional<AndroidOwnerHighWater> VerifyAndroidAuthorityDocument(
    std::string_view body,
    uint64_t expected_generation,
    const DesktopIdentityMetadata& identity,
    int64_t now_ms);

// The proposal's reviewed display and signed receipt use the same canonical
// field and digest verification as durable authority documents.
struct AndroidProposalReview {
  base::DictValue display;
  std::string canonical_json;
  std::string digest;
  uint64_t generation;
  int64_t expires_at_ms;
};

std::optional<AndroidProposalReview> VerifyAndroidProposalForReview(
    std::string_view body,
    const DesktopIdentityMetadata& identity,
    int64_t now_ms);

struct AndroidSignedDecision {
  std::string document;
  std::string receipt;
  std::string receipt_digest;
  std::string target_ref;
  uint64_t generation;
  uint64_t review_generation;
};

struct AndroidRecoveryReview {
  base::DictValue display;
  std::string challenge_digest;
};

struct AndroidSignedRecovery {
  std::string snapshot;
  std::string snapshot_digest;
};

// Verify the engine's exact recovery challenge without exposing owner records.
std::optional<AndroidRecoveryReview> VerifyAndroidRecoveryForReview(
    std::string_view body,
    const DesktopIdentityMetadata& identity,
    int64_t now_ms);

// Construct the full recovery snapshot from the verified on-disk authority.
std::optional<AndroidSignedRecovery> SignAndroidAuthorityRecovery(
    std::string_view challenge,
    std::string_view expected_display_digest,
    std::string_view document,
    const AndroidOwnerHighWater& head,
    const DesktopIdentityKey& identity,
    int64_t now_ms);

// Build the next store document from the exact displayed proposal and the
// already authenticated current head. The caller must durably commit the
// returned document before delivering the receipt to the engine.
std::optional<AndroidSignedDecision> SignAndroidOwnerDecision(
    std::string_view proposal,
    std::string_view expected_display_digest,
    std::optional<std::string_view> document,
    const AndroidOwnerHighWater& head,
    const DesktopIdentityKey& identity,
    int64_t now_ms);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_AUTHORITY_DOCUMENT_H_
