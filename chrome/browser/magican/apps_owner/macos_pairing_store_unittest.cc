// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_pairing_store.h"

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "chrome/browser/magican/apps_owner/apps_owner_dispatcher.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

TEST(MacosPairingStoreTest, RequiresSettingsAndRejectsStaleOrEarlierState) {
  constexpr std::string_view kInitial = R"({"generation_floor":0})";
  constexpr std::string_view kNext =
      R"({"generation_floor":18446744073709551615})";
  const auto verify =
      [&](std::string_view bytes) -> std::optional<MacosPairingFloor> {
    if (bytes != kInitial && bytes != kNext) {
      return std::nullopt;
    }
    return MacosPairingFloor{"blake3:" + std::string(64, 'a'),
                             bytes == kNext ? UINT64_MAX : 0,
                             bytes == kNext ? 1u : 0u};
  };
  base::ScopedTempDir temporary;
  ASSERT_TRUE(temporary.CreateUniqueTempDirUnderPath(base::FilePath("/tmp")));
  const auto data = StateDirectory::OpenAppData(temporary.GetPath());
  ASSERT_TRUE(data.has_value());
  const auto control = data->OpenPrivateChild(kOwnerDirectory, true);
  ASSERT_TRUE(control.has_value());
  ASSERT_TRUE(control->Replace(kOwnerMarker, "browser\n", 16).has_value());
  const auto owner = OwnerStore::OpenForBrowser(temporary.GetPath());
  ASSERT_TRUE(owner.has_value());
  const auto store = MacosPairingStore::Open(*owner);
  ASSERT_TRUE(store.has_value());

  const auto refused = store->Replace(std::nullopt, kInitial, verify);
  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(StoreError::kWrongOwner, refused.error());
  const auto initial = store->Replace(std::nullopt, kInitial, verify, true);
  ASSERT_TRUE(initial.has_value());
  const auto advanced = store->Replace(initial->digest, kNext, verify);
  ASSERT_TRUE(advanced.has_value());
  const auto stale = store->Replace(initial->digest, kNext, verify);
  ASSERT_FALSE(stale.has_value());
  EXPECT_EQ(StoreError::kBusy, stale.error());
  const auto rollback = store->Replace(advanced->digest, kInitial, verify);
  ASSERT_FALSE(rollback.has_value());
  EXPECT_EQ(StoreError::kInvalid, rollback.error());

  const auto loaded = store->Load(verify);
  ASSERT_TRUE(loaded.has_value());
  ASSERT_TRUE(loaded->has_value());
  EXPECT_EQ(kNext, (**loaded).json);
  EXPECT_EQ(UINT64_MAX, (**loaded).floor.generation);
}

TEST(MacosPairingStoreTest, RevocationFencesAdmissionUntilHeldActionSettles) {
  constexpr std::string_view kInitial = "verified initial pairing state";
  constexpr std::string_view kActive = "verified active pairing";
  constexpr std::string_view kRevoked = "verified revocation tombstone";
  const std::string host_identity_digest = "blake3:" + std::string(64, 'a');
  const auto verify =
      [&](std::string_view bytes) -> std::optional<MacosPairingFloor> {
    if (bytes == kInitial) {
      return MacosPairingFloor{host_identity_digest, 0, 0};
    }
    if (bytes != kActive && bytes != kRevoked) {
      return std::nullopt;
    }
    return MacosPairingFloor{host_identity_digest,
                             bytes == kActive ? 3u : 4u, 1u};
  };
  base::ScopedTempDir temporary;
  ASSERT_TRUE(temporary.CreateUniqueTempDirUnderPath(base::FilePath("/tmp")));
  const auto data = StateDirectory::OpenAppData(temporary.GetPath());
  ASSERT_TRUE(data);
  const auto control = data->OpenPrivateChild(kOwnerDirectory, true);
  ASSERT_TRUE(control);
  ASSERT_TRUE(control->Replace(kOwnerMarker, "browser\n", 16));

  base::ScopedFD held_action;
  {
    const auto owner = OwnerStore::OpenForBrowser(temporary.GetPath());
    ASSERT_TRUE(owner);
    const auto store = MacosPairingStore::Open(*owner);
    ASSERT_TRUE(store);
    // Settings initializes a missing record at generation and TCC epoch zero.
    const auto initial = store->Replace(
        std::nullopt, kInitial, verify,
        /*trusted_settings_initialization=*/true);
    ASSERT_TRUE(initial.has_value());
    ASSERT_TRUE(store->Replace(initial->digest, kActive, verify).has_value());
    EXPECT_FALSE(MacosRevocationPending(*control));
    held_action = owner->HoldLease();
    ASSERT_TRUE(held_action.is_valid());
  }

  base::ScopedClosureRunner clear_gate(
      base::BindOnce(&CompleteBrowserMacosRevocation));
  auto revocation = BeginBrowserMacosRevocation();
  ASSERT_TRUE(revocation);
  EXPECT_TRUE(BrowserMacosRevocationPending());
  ASSERT_TRUE(SetMacosRevocationPending(*control, true));
  RequestBrowserAppsStop();
  EXPECT_FALSE(BeginBrowserMacosRevocation());
  const auto busy_owner = OwnerStore::OpenForBrowser(temporary.GetPath());
  ASSERT_FALSE(busy_owner);
  EXPECT_EQ(StoreError::kBusy, busy_owner.error());
  EXPECT_TRUE(MacosRevocationPending(*control));

  // S3's private child keeps the same lease until terminal exit.
  held_action.reset();
  {
    const auto owner = OwnerStore::OpenForBrowser(temporary.GetPath());
    ASSERT_TRUE(owner);
    EXPECT_TRUE(MacosRevocationPending(owner->coordination()));
    const auto store = MacosPairingStore::Open(*owner);
    ASSERT_TRUE(store);
    const auto previous = store->Load(verify);
    ASSERT_TRUE(previous.has_value());
    ASSERT_TRUE(previous->has_value());
    ASSERT_TRUE(store->Replace((**previous).digest, kRevoked, verify));
    ASSERT_TRUE(SetMacosRevocationPending(owner->coordination(), false));
    CompleteBrowserMacosRevocation();
    EXPECT_FALSE(BrowserMacosRevocationPending());
  }
  const auto reopened = OwnerStore::OpenForBrowser(temporary.GetPath());
  ASSERT_TRUE(reopened);
  const auto store = MacosPairingStore::Open(*reopened);
  ASSERT_TRUE(store);
  const auto record = store->Load(verify);
  ASSERT_TRUE(record.has_value());
  ASSERT_TRUE(record->has_value());
  EXPECT_EQ(kRevoked, (**record).json);
  EXPECT_FALSE(MacosRevocationPending(reopened->coordination()));
}

}  // namespace
}  // namespace magican::apps_owner
