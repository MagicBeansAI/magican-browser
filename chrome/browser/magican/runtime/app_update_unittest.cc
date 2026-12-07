// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/app_update.h"

#include <fcntl.h>

#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "base/base64.h"
#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/files/scoped_temp_dir.h"
#include "base/json/json_writer.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/app_update_key.h"
#include "chrome/browser/magican/runtime/image_update.h"
#include "chrome/common/magican_update_launch_lock.h"
#include "crypto/keypair.h"
#include "crypto/sign.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

// Published RFC 8032 test vector 1. Used only to sign test payloads.
constexpr std::array<uint8_t, 32> kTestSeed = {
    0x9d, 0x61, 0xb1, 0x9d, 0xef, 0xfd, 0x5a, 0x60, 0xba, 0x84, 0x4a,
    0xf4, 0x92, 0xec, 0x2c, 0xc4, 0x44, 0x49, 0xc5, 0x69, 0x7b, 0x32,
    0x69, 0x19, 0x70, 0x3b, 0xac, 0x03, 0x1c, 0xae, 0x7f, 0x60};
constexpr std::array<uint8_t, 32> kTestPublicKey = {
    0xd7, 0x5a, 0x98, 0x01, 0x82, 0xb1, 0x0a, 0xb7, 0xd5, 0x4b, 0xfe,
    0xd3, 0xc9, 0x64, 0x07, 0x3a, 0x0e, 0xe1, 0x72, 0xf3, 0xda, 0xa6,
    0x23, 0x25, 0xaf, 0x02, 0x1a, 0x68, 0xf7, 0x07, 0x51, 0x1a};
constexpr char kDmgBase[] = "https://updates.example/stable/";
constexpr char kDmg[] = "https://updates.example/stable/Magican.dmg";
constexpr char kDigest[] =
    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

std::string Payload(std::string_view version,
                    std::string_view url = kDmg,
                    double size = 70000000,
                    std::string_view digest = kDigest) {
  auto json = base::WriteJson(base::DictValue()
                                  .Set("version", version)
                                  .Set("url", url)
                                  .Set("size", size)
                                  .Set("sha256", digest));
  return *json + "\n";
}

std::string Envelope(std::string_view payload, std::string_view signed_text) {
  const auto signature = crypto::sign::Sign(
      crypto::sign::ED25519,
      crypto::keypair::PrivateKey::FromEd25519PrivateKey(kTestSeed),
      base::as_byte_span(signed_text));
  return *base::WriteJson(base::DictValue()
                              .Set("payload", payload)
                              .Set("signature", base::Base64Encode(signature)));
}

auto Verify(std::string_view payload,
            std::string_view running = "158.0.8127.88") {
  return ReadAppUpdateFeed(Envelope(payload, payload), kTestPublicKey,
                           GURL(kDmgBase), base::Version(running));
}

TEST(MagicanAppUpdate, AcceptsOnlyAValidNewerSignedRelease) {
  const auto offered = Verify(Payload("158.0.8127.89"));
  ASSERT_TRUE(offered.has_value());
  ASSERT_TRUE(offered->has_value());
  EXPECT_EQ((*offered)->version.GetString(), "158.0.8127.89");
  EXPECT_EQ((*offered)->url, GURL(kDmg));
  EXPECT_EQ((*offered)->size, 70000000);
  EXPECT_EQ((*offered)->sha256[0], 0xba);
  for (const auto* current : {"158.0.8127.89", "158.0.8127.90"}) {
    const auto skipped = Verify(Payload("158.0.8127.89"), current);
    ASSERT_TRUE(skipped.has_value());
    EXPECT_FALSE(skipped->has_value());
  }
}

TEST(MagicanAppUpdate, RejectsChangedBytesMalformedEnvelopesAndPlaceholder) {
  const auto signed_text = Payload("158.0.8127.89");
  EXPECT_FALSE(ReadAppUpdateFeed(Envelope(signed_text + " ", signed_text),
                                 kTestPublicKey, GURL(kDmgBase),
                                 base::Version("158.0.8127.88"))
                   .has_value());
  EXPECT_FALSE(ReadAppUpdateFeed(R"({"payload":"{}","signature":"a"})",
                                 kTestPublicKey, GURL(kDmgBase),
                                 base::Version("158.0.8127.88"))
                   .has_value());
  constexpr std::array<uint8_t, 32> placeholder = {};
  EXPECT_FALSE(AppUpdateKeyConfigured(placeholder));
  EXPECT_FALSE(ReadAppUpdateFeed(Envelope(signed_text, signed_text),
                                 placeholder, GURL(kDmgBase),
                                 base::Version("158.0.8127.88"))
                   .has_value());
}

TEST(MagicanAppUpdate, BoundsTheSignedAsset) {
  for (const auto* url : {"http://updates.example/stable/Magican.dmg",
                          "https://updates.example.evil/stable/Magican.dmg",
                          "https://updates.example/stable-other/Magican.dmg",
                          "https://updates.example/stable/%2fMagican.dmg",
                          "https://user@updates.example/stable/Magican.dmg"}) {
    EXPECT_FALSE(Verify(Payload("158.0.8127.89", url)).has_value()) << url;
  }
  for (const double size :
       {0.0, -1.0, 1.25, double{kMaxAppUpdateDmgBytes} + 1}) {
    EXPECT_FALSE(Verify(Payload("158.0.8127.89", kDmg, size)).has_value());
  }
  EXPECT_FALSE(Verify(Payload("158.0")).has_value());
  EXPECT_FALSE(Verify(Payload("158.0.8127.89", kDmg, 1, "xyz")).has_value());
}

TEST(MagicanAppUpdate, PreflightRefusesBeforeAnInPlaceInstall) {
  const AppUpdatePreflight ready = {
      .mac = true, .real_bundle_path = true, .writable_parent = true};
  EXPECT_FALSE(AppUpdatePreflightRefusal(ready));
  for (auto field :
       {&AppUpdatePreflight::mac, &AppUpdatePreflight::from_disk_image,
        &AppUpdatePreflight::translocated,
        &AppUpdatePreflight::real_bundle_path,
        &AppUpdatePreflight::read_only_volume,
        &AppUpdatePreflight::writable_parent}) {
    auto facts = ready;
    facts.*field = !(facts.*field);
    EXPECT_TRUE(AppUpdatePreflightRefusal(facts));
  }
}

TEST(MagicanAppUpdate, RecordDerivesSiblingPathsAndRefusesInvalidState) {
  const base::FilePath bundle("/Applications/Magican.app");
  for (const auto phase :
       {AppUpdatePhase::kPreparing, AppUpdatePhase::kReady,
        AppUpdatePhase::kSwapping, AppUpdatePhase::kSwapped}) {
    const auto json = EncodeAppUpdateRecord(
        AppUpdateRecord(phase, base::Version("158.0.8127.89"), bundle));
    ASSERT_TRUE(json);
    const auto record = DecodeAppUpdateRecord(*json);
    ASSERT_TRUE(record);
    EXPECT_EQ(record->version.GetString(), "158.0.8127.89");
    EXPECT_EQ(record->bundle, bundle);
    EXPECT_EQ(record->phase, phase);
    EXPECT_FALSE(record->artifact_bound);
  }
  EXPECT_EQ(AppUpdateStagedPath(bundle).value(),
            "/Applications/Magican.app.update");
  EXPECT_EQ(AppUpdatePreviousPath(bundle).value(),
            "/Applications/Magican.app.previous");
  EXPECT_FALSE(DecodeAppUpdateRecord(
      R"({"schema":2,"state":"ready","version":"158.0.8127.89","bundle":"/a.app"})"));
  EXPECT_FALSE(DecodeAppUpdateRecord(
      R"({"schema":1,"state":"ready","version":"158.0.8127.89","bundle":"/A/../a.app"})"));
}

TEST(MagicanAppUpdate, StateCarriesAppAndContainerResultsIndependently) {
  const auto update = UpdateStateValue(
      "sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
      "sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
      "magician:latest", base::Time::UnixEpoch(),
      {.error = "The app update signature is invalid."});
  EXPECT_TRUE(update.FindDict("container_update"));
  EXPECT_EQ(update.FindBool("has_app_update"), false);
  ASSERT_TRUE(update.FindString("app_update_error"));
  EXPECT_EQ(*update.FindString("app_update_error"),
            "The app update signature is invalid.");
  const auto offer = UpdateStateValue("", "", "", base::Time::UnixEpoch(),
                                      {.version = "158.0.8127.89"});
  EXPECT_EQ(offer.FindBool("has_app_update"), true);
  ASSERT_TRUE(offer.FindString("app_update_version"));
  EXPECT_EQ(*offer.FindString("app_update_version"), "158.0.8127.89");
  EXPECT_TRUE(offer.Find("app_update_error")->is_none());
  EXPECT_EQ(update.FindBool("app_updates_configured"), false);
  const AppUpdateAsset asset(base::Version("158.0.8127.89"),
                             GURL("https://downloads.example/Magican.dmg"), 42,
                             std::array<uint8_t, 32>{});
  AppUpdateOfferMatch match;
  match.version = "158.0.8127.89";
  match.url = asset.url;
  match.size = 42;
  EXPECT_TRUE(SameAppUpdateOffer(asset, match));
  match.size = 43;
  EXPECT_FALSE(SameAppUpdateOffer(asset, match));
}

TEST(MagicanAppUpdate,
     RecordsIntentBeforeExchangeAndKeepsFailedParkingPending) {
  using enum AppUpdatePhase;
  const AppUpdateRecord initial(kReady, base::Version("158.0.8127.89"),
                                base::FilePath("/Applications/Magican.app"));
  std::vector<AppUpdatePhase> writes;
  std::vector<std::string_view> steps;
  const auto write = [&](const AppUpdateRecord& record) {
    steps.push_back("write");
    writes.push_back(record.phase);
    return true;
  };
  const auto exchange = [&] {
    steps.push_back("exchange");
    return true;
  };
  const auto register_app = [&] { steps.push_back("register"); };
  for (const bool park : {true, false}) {
    writes.clear();
    steps.clear();
    EXPECT_TRUE(
        CommitPreparedAppUpdate(initial, {.write = write,
                                          .exchange = exchange,
                                          .park_previous =
                                              [&] {
                                                steps.push_back("park");
                                                return park;
                                              },
                                          .register_app = register_app}));
    EXPECT_EQ(writes, park ? (std::vector{kSwapping, kSwapped})
                           : (std::vector{kSwapping}));
    EXPECT_EQ(steps,
              park ? (std::vector<std::string_view>{"write", "exchange", "park",
                                                    "write", "register"})
                   : (std::vector<std::string_view>{"write", "exchange", "park",
                                                    "register"}));
  }
}

TEST(MagicanAppUpdate, RefusesExchangeWithoutARecordAndRearmsAfterFailure) {
  using enum AppUpdatePhase;
  const AppUpdateRecord initial(kReady, base::Version("158.0.8127.89"),
                                base::FilePath("/Applications/Magican.app"));
  for (const bool record_writable : {false, true}) {
    std::vector<AppUpdatePhase> writes;
    int exchanges = 0;
    EXPECT_FALSE(CommitPreparedAppUpdate(
        initial,
        {.write =
             [&](const AppUpdateRecord& record) {
               writes.push_back(record.phase);
               return record_writable;
             },
         .exchange =
             [&] {
               ++exchanges;
               return false;
             },
         .park_previous =
             [] {
               ADD_FAILURE() << "Parking after a failed swap";
               return false;
             },
         .register_app = [] { ADD_FAILURE() << "No swap to register"; }}));
    EXPECT_EQ(exchanges, record_writable ? 1 : 0);
    EXPECT_EQ(writes, record_writable ? (std::vector{kSwapping, kReady})
                                      : (std::vector{kSwapping}));
  }
}

TEST(MagicanAppUpdate, LaunchAfterTheLastProcessCheckWaitsForExchange) {
  base::ScopedTempDir directory;
  ASSERT_TRUE(directory.CreateUniqueTempDir());
  const auto& parent = directory.GetPath().value();
  base::ScopedFD current(
      open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  base::ScopedFD launch(
      open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  ASSERT_TRUE(current.is_valid() && launch.is_valid());
  ASSERT_EQ(MagicanUpdateFlock(current.get(), LOCK_SH), 0);
  ASSERT_EQ(MagicanUpdateFlock(launch.get(), LOCK_SH | LOCK_NB), 0);
  EXPECT_NE(MagicanUpdateFlock(current.get(), LOCK_EX | LOCK_NB), 0);
  ASSERT_EQ(MagicanUpdateFlock(launch.get(), LOCK_UN), 0);
  ASSERT_EQ(MagicanUpdateFlock(current.get(), LOCK_EX | LOCK_NB), 0);
  // A launch that enters after the process check, before the rename, cannot
  // enter the versioned framework while this descriptor remains exclusive.
  EXPECT_NE(MagicanUpdateFlock(launch.get(), LOCK_SH | LOCK_NB), 0);
  current.reset();
  EXPECT_EQ(MagicanUpdateFlock(launch.get(), LOCK_SH | LOCK_NB), 0);
}

TEST(MagicanAppUpdate, SearchOnlyParentStillParticipatesInUpdateLock) {
  base::ScopedTempDir parent;
  ASSERT_TRUE(parent.CreateUniqueTempDir());
  const auto executable = parent.GetPath().AppendASCII("Magican");
  ASSERT_TRUE(base::WriteFile(executable, "launcher"));
  ASSERT_TRUE(base::SetPosixFilePermissions(executable, 0700));
  base::ScopedFD installer(
      MagicanAcquireLaunchLock(parent.GetPath().value().c_str()));
  ASSERT_TRUE(installer.is_valid());

  ASSERT_TRUE(base::SetPosixFilePermissions(parent.GetPath(), 0100));
  EXPECT_EQ(access(executable.value().c_str(), X_OK), 0);
  base::ScopedFD reader(
      open(parent.GetPath().value().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  base::ScopedFD launcher(
      MagicanAcquireLaunchLock(parent.GetPath().value().c_str()));
  ASSERT_TRUE(base::SetPosixFilePermissions(parent.GetPath(), 0700));
  if (geteuid() != 0) {
    EXPECT_FALSE(reader.is_valid());
  }
  ASSERT_TRUE(launcher.is_valid());
  EXPECT_NE(MagicanUpdateFlock(installer.get(), LOCK_EX | LOCK_NB), 0);
}

TEST(MagicanAppUpdate, UnavailableLaunchLockReturnsWithoutALease) {
  base::ScopedTempDir parent;
  ASSERT_TRUE(parent.CreateUniqueTempDir());
  const auto missing = parent.GetPath().AppendASCII("missing");
  EXPECT_EQ(MagicanAcquireLaunchLock(missing.value().c_str()), -1);
}

TEST(MagicanAppUpdate, RetiresVerifiedStageSupersededByManualInstallOrFeed) {
  using enum AppUpdateStageAction;
  const base::Version a("158.0.8127.88");
  const base::Version b("158.0.8127.89");
  const base::Version c("158.0.8127.90");
  const base::Version d("158.0.8127.91");
  const AppUpdateRecord ready(AppUpdatePhase::kReady, b,
                              base::FilePath("/Applications/Magican.app"));
  EXPECT_EQ(DecideAppUpdateStage(&ready, b, c, true, b, nullptr), kRetire);
  EXPECT_EQ(DecideAppUpdateStage(&ready, c, d, true, b, nullptr), kRetire);
  EXPECT_EQ(DecideAppUpdateStage(&ready, a, c, true, b, nullptr), kRetire);
  // A schema 1 receipt names the version only. The staged app is
  // unverifiable, so the same version is retired and downloaded again.
  EXPECT_EQ(DecideAppUpdateStage(&ready, a, b, true, b, nullptr), kRetire);
  EXPECT_EQ(DecideAppUpdateStage(&ready, a, c, false, std::nullopt, nullptr),
            kDownload);
  EXPECT_EQ(DecideAppUpdateStage(&ready, b, c, true, a, nullptr), kRefuse);
  EXPECT_EQ(DecideAppUpdateStage(&ready, b, c, true, std::nullopt, nullptr),
            kRefuse);
  EXPECT_EQ(DecideAppUpdateStage(nullptr, b, c, true, b, nullptr), kRefuse);
}

TEST(MagicanAppUpdate, ReusesStagedBundleOnlyWhenTheBoundArtifactMatches) {
  using enum AppUpdateStageAction;
  const base::Version installed("158.0.8127.88");
  const base::Version version("158.0.8127.89");
  const base::FilePath bundle("/Applications/Magican.app");
  constexpr char kUrl[] = "https://downloads.example/Magican.dmg";
  std::array<uint8_t, 32> sha256;
  sha256.fill(0xab);
  const AppUpdateAsset offer(version, GURL(kUrl), 42, sha256);
  AppUpdateRecord ready(AppUpdatePhase::kReady, version, bundle);
  ASSERT_TRUE(BindAppUpdateArtifact(ready, offer));
  EXPECT_TRUE(RecordBindsAppUpdateOffer(ready, offer));
  EXPECT_EQ(
      DecideAppUpdateStage(&ready, installed, version, true, version, &offer),
      kReuse);
  AppUpdateRecord preparing = ready;
  preparing.phase = AppUpdatePhase::kPreparing;
  EXPECT_EQ(DecideAppUpdateStage(&preparing, installed, version, true, version,
                                 &offer),
            kRetire);

  AppUpdateAsset other_digest = offer;
  other_digest.sha256[0] ^= 0xff;
  EXPECT_EQ(DecideAppUpdateStage(&ready, installed, version, true, version,
                                 &other_digest),
            kRetire);
  const AppUpdateAsset other_url(
      version, GURL("https://downloads.example/Other.dmg"), 42, sha256);
  EXPECT_EQ(DecideAppUpdateStage(&ready, installed, version, true, version,
                                 &other_url),
            kRetire);
  AppUpdateAsset other_size = offer;
  other_size.size = 43;
  EXPECT_EQ(DecideAppUpdateStage(&ready, installed, version, true, version,
                                 &other_size),
            kRetire);
  const AppUpdateRecord unbound(AppUpdatePhase::kReady, version, bundle);
  EXPECT_EQ(
      DecideAppUpdateStage(&unbound, installed, version, true, version, &offer),
      kRetire);

  const auto json = EncodeAppUpdateRecord(ready);
  ASSERT_TRUE(json);
  const auto decoded = DecodeAppUpdateRecord(*json);
  ASSERT_TRUE(decoded);
  EXPECT_TRUE(decoded->artifact_bound);
  EXPECT_EQ(decoded->phase, AppUpdatePhase::kReady);
  EXPECT_EQ(decoded->url, offer.url);
  EXPECT_EQ(decoded->size, 42);
  EXPECT_EQ(decoded->sha256, sha256);
  EXPECT_TRUE(AppUpdateReceiptsBindSameOffer(ready, *decoded));
  AppUpdateRecord swapped = *decoded;
  swapped.phase = AppUpdatePhase::kSwapping;
  EXPECT_TRUE(AppUpdateReceiptsBindSameOffer(ready, swapped));
  swapped.sha256[0] ^= 0xff;
  EXPECT_FALSE(AppUpdateReceiptsBindSameOffer(ready, swapped));

  constexpr char kBound[] =
      R"({"schema":2,"state":"ready","version":"158.0.8127.89","bundle":"/Applications/Magican.app","url":"https://downloads.example/Magican.dmg","size":"42","sha256":"abababababababababababababababababababababababababababababababab"})";
  const auto parsed = DecodeAppUpdateRecord(kBound);
  ASSERT_TRUE(parsed);
  EXPECT_TRUE(RecordBindsAppUpdateOffer(*parsed, offer));
  EXPECT_FALSE(DecodeAppUpdateRecord(
      R"({"schema":2,"state":"ready","version":"158.0.8127.89","bundle":"/Applications/Magican.app","url":"https://downloads.example/Magican.dmg","size":42,"sha256":"abababababababababababababababababababababababababababababababab"})"));
  EXPECT_FALSE(DecodeAppUpdateRecord(
      R"({"schema":2,"state":"ready","version":"158.0.8127.89","bundle":"/Applications/Magican.app","url":"https://downloads.example/Magican.dmg","size":"042","sha256":"abababababababababababababababababababababababababababababababab"})"));
  EXPECT_FALSE(DecodeAppUpdateRecord(
      R"({"schema":2,"state":"ready","version":"158.0.8127.89","bundle":"/Applications/Magican.app","url":"https://downloads.example/Magican.dmg","size":"42","sha256":"ABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABAB"})"));
  EXPECT_FALSE(DecodeAppUpdateRecord(
      R"({"schema":2,"state":"ready","version":"158.0.8127.89","bundle":"/Applications/Magican.app","url":"http://downloads.example/Magican.dmg","size":"42","sha256":"abababababababababababababababababababababababababababababababab"})"));
  EXPECT_FALSE(DecodeAppUpdateRecord(
      R"({"schema":1,"state":"ready","version":"158.0.8127.89","bundle":"/Applications/Magican.app","url":"https://downloads.example/Magican.dmg","size":"42","sha256":"abababababababababababababababababababababababababababababababab"})"));
  AppUpdateRecord rejected(AppUpdatePhase::kReady, version, bundle);
  EXPECT_FALSE(BindAppUpdateArtifact(
      rejected, AppUpdateAsset(version, GURL("http://downloads.example/m.dmg"),
                               42, sha256)));
  EXPECT_FALSE(rejected.artifact_bound);
}

TEST(MagicanAppUpdate, ClearsMovedPreparingReceiptOnlyWithNoArtifacts) {
  AppUpdateRecord record(AppUpdatePhase::kPreparing,
                         base::Version("158.0.8127.89"),
                         base::FilePath("/Applications/Old Magican.app"));
  EXPECT_TRUE(CanClearMovedAppUpdatePreparation(record, false));
  EXPECT_FALSE(CanClearMovedAppUpdatePreparation(record, true));
  record.phase = AppUpdatePhase::kReady;
  EXPECT_FALSE(CanClearMovedAppUpdatePreparation(record, false));
  record.phase = AppUpdatePhase::kSwapping;
  EXPECT_FALSE(CanClearMovedAppUpdatePreparation(record, false));
}

}  // namespace
}  // namespace magican::runtime
