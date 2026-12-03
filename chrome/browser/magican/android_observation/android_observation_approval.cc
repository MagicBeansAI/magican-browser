// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/android_observation/android_observation_approval.h"

#include <optional>
#include <string_view>

#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "chrome/browser/magican/apps_owner/android_authority_document.h"
#include "chrome/browser/magican/apps_owner/android_authority_store.h"
#include "chrome/browser/magican/apps_owner/android_owner_status.h"
#include "chrome/browser/magican/apps_owner/desktop_identity.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"

namespace magican::android_observation {

base::FilePath AppsOwnerAppData(const base::FilePath& home) {
  return home.AppendASCII(
      "Library/Application Support/ai.magicbeans.magican.desktop");
}

base::expected<ApprovedOwner, std::string> ApproveAndroidObservation(
    const base::FilePath& app_data) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (!app_data.IsAbsolute()) {
    return base::unexpected("The typed Apps store is unavailable.");
  }
  const auto owner = apps_owner::OwnerStore::OpenForBrowser(app_data);
  if (!owner.has_value()) {
    switch (owner.error()) {
      case apps_owner::StoreError::kWrongOwner:
        return base::unexpected(
            "Magican Desktop still owns typed Apps on this Mac. Approve in "
            "Magican Desktop instead.");
      case apps_owner::StoreError::kBusy:
        return base::unexpected(
            "The typed Apps owner is busy. Try again in a moment.");
      case apps_owner::StoreError::kInvalid:
      case apps_owner::StoreError::kUnavailable:
        break;
    }
    return base::unexpected("The typed Apps store is unavailable.");
  }
  // The only confirmed Load: Keychain may ask, and a missing identity is
  // created here and nowhere else.
  const auto identity = apps_owner::DesktopIdentityKey::Load(
      *owner, /*trusted_settings_confirmation=*/true);
  if (!identity.has_value()) {
    return base::unexpected(
        identity.error() == apps_owner::StoreError::kInvalid
            ? "The Desktop identity in Keychain is not valid."
            : "Keychain access was not approved.");
  }
  const auto store = apps_owner::AndroidAuthorityStore::Open(
      *owner, identity->metadata().fingerprint);
  if (!store.has_value()) {
    return base::unexpected("The Android authority record is unavailable.");
  }
  const int64_t now_ms = base::Time::Now().InMillisecondsSinceUnixEpoch();
  std::optional<apps_owner::AndroidOwnerHighWater> high_water;
  const auto recovered = store->Recover(
      [&](std::string_view document, uint64_t generation) {
        high_water = apps_owner::VerifyAndroidAuthorityDocument(
            document, generation, identity->metadata(), now_ms);
        return high_water.has_value();
      },
      /*trusted_settings_confirmation=*/true);
  if (!recovered.has_value() || (*recovered && !high_water)) {
    return base::unexpected(
        "The Android authority record could not be verified.");
  }
  return ApprovedOwner{
      .identity_fingerprint = identity->metadata().fingerprint,
      .owner_generation = high_water ? high_water->generation : 0,
  };
}

}  // namespace magican::android_observation
