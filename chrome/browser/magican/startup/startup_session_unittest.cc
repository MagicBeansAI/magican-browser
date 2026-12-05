// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/startup_session.h"

#include <array>
#include <string>

#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "base/values.h"
#include "chrome/common/magican_ui_origin.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::startup {
namespace {

constexpr uintptr_t kProfile = 1;
constexpr uintptr_t kOtherProfile = 2;
constexpr char kTitle[] = "PRIVATE_FEED_TITLE";

class FakeCipher : public StartupCipher {
 public:
  KeyStatus key{KeyKind::kKeychain, "key-1"};
  bool fail_encrypt = false;
  int decrypts = 0;

  KeyStatus status() const override { return key; }

  std::optional<std::string> Encrypt(std::string_view plaintext) override {
    if (fail_encrypt || !KeyQualifies(key.kind) || key.key_id.empty()) {
      return std::nullopt;
    }
    return "enc:" + base::HexEncodeLower(base::as_byte_span(plaintext));
  }

  std::optional<std::string> Decrypt(std::string_view) override {
    ++decrypts;
    return std::nullopt;
  }
};

class FailNextWrite : public StartupStore {
 public:
  explicit FailNextWrite(StartupStore* inner) : inner_(inner) {}

  bool fail_next = false;

  std::optional<StartupRecord> Read(std::string_view profile_id) override {
    return inner_->Read(profile_id);
  }

  bool Write(std::string_view profile_id, const StartupRecord& record) override {
    if (fail_next) {
      fail_next = false;
      return false;
    }
    return inner_->Write(profile_id, record);
  }

 private:
  raw_ptr<StartupStore> inner_;
};

base::Time Now() {
  return base::Time::FromMillisecondsSinceUnixEpoch(1'700'000'000'000);
}

std::array<uint8_t, 32> Nonce(uint8_t fill) {
  std::array<uint8_t, 32> bytes{};
  bytes.fill(fill);
  return bytes;
}

StartupDocument Doc(const char* path = "/home",
                    const char* origin = chrome::kPackagedMagicanUiOrigin) {
  StartupDocument document;
  document.profile_key = kProfile;
  document.primary_main_frame = true;
  document.visible = true;
  document.navigation_id = 11;
  document.origin = origin;
  document.path = path;
  return document;
}

std::string ProjectionJson(std::string_view title, int feed_cards = 1) {
  base::ListValue feed;
  for (int i = 0; i < feed_cards; ++i) {
    feed.Append(base::DictValue()
                    .Set("id", "f" + base::NumberToString(i))
                    .Set("title", std::string(title))
                    .Set("status", "open"));
  }
  return base::WriteJson(
             base::DictValue()
                 .Set("schema", kProjectionSchema)
                 .Set("revision", "rev-1")
                 .Set("feed", std::move(feed))
                 .Set("drops", base::ListValue())
                 .Set("conversations", base::ListValue())
                 .Set("crew", base::ListValue()))
      .value_or(std::string());
}

class FeedFirstSessionTest : public testing::Test {
 protected:
  void SetUp() override {
    cipher_.key = {KeyKind::kKeychain, "key-1"};
    session_ = std::make_unique<StartupSession>(&store_, &cipher_, "install-1",
                                                Nonce(4));
    session_->Touch(kProfile, "profile-a");
  }

  GrantEnvelope Envelope(std::string json = ProjectionJson(kTitle),
                         std::string key_id = "key-1") {
    GrantEnvelope grant;
    grant.process_nonce = session_->process_nonce();
    grant.installation_id = "install-1";
    grant.profile_nonce = session_->profile_nonce_for_testing(kProfile);
    grant.scope = Scope{"ada", "studio"};
    grant.engine_session_generation = "boot-1";
    grant.epoch = session_->epoch_for_testing(kProfile);
    grant.schema = kProjectionSchema;
    grant.expiry = Now() + base::Hours(2);
    grant.key_id = std::move(key_id);
    grant.digest = DigestHex(json);
    grant.projection_json = std::move(json);
    return grant;
  }

  bool Accept(GrantEnvelope grant) {
    return session_->AcceptGrant(kProfile, grant,
                                 session_->publish_generation_for_testing(kProfile),
                                 Now());
  }

  std::string Context(const StartupDocument& document = Doc()) {
    return session_->ContextJson(document, true, Now());
  }

  std::string SavedTitle(const std::string& json) {
    std::optional<base::DictValue> root =
        base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
    if (!root) {
      return std::string();
    }
    const base::Value* saved = root->Find("saved");
    if (!saved || saved->is_none()) {
      return std::string();
    }
    const base::DictValue* projection = saved->GetDict().FindDict("projection");
    const base::ListValue* feed =
        projection ? projection->FindList("feed") : nullptr;
    if (!feed || feed->empty()) {
      return std::string();
    }
    const std::string* title = feed->begin()->GetDict().FindString("title");
    return title ? *title : std::string();
  }

  // AcceptGrant syncs the key before it checks the envelope. A test that
  // changes the key has to sync first, or the envelope's epoch is stale.
  void SyncKey() { (void)session_->authority_for_testing(kProfile); }

  MemoryStartupStore store_;
  FakeCipher cipher_;
  std::unique_ptr<StartupSession> session_;
};

TEST_F(FeedFirstSessionTest, FreshProcessShowsStartersFromAnIntactRecord) {
  EXPECT_TRUE(Accept(Envelope()));
  const StartupRecord* saved = store_.Find("profile-a");
  ASSERT_NE(saved, nullptr);
  EXPECT_FALSE(saved->ciphertext.empty());
  EXPECT_EQ(saved->ciphertext.find(kTitle), std::string::npos);
  EXPECT_EQ(cipher_.decrypts, 0);

  StartupSession restarted(&store_, &cipher_, "install-1", Nonce(9));
  restarted.Touch(kProfile, "profile-a");
  const std::string json = restarted.ContextJson(Doc(), true, Now());
  EXPECT_EQ(SavedTitle(json), "");
  EXPECT_EQ(json.find(kTitle), std::string::npos);
  EXPECT_EQ(cipher_.decrypts, 0);
  EXPECT_NE(json.find("\"unknown\""), std::string::npos);
  EXPECT_NE(json.find("\"work\""), std::string::npos);
}

TEST_F(FeedFirstSessionTest, AcceptGrantPublishesTheValidatedView) {
  std::string raw = ProjectionJson(kTitle);
  raw.insert(1, "\"token\":\"SECRET_TOKEN\",");
  GrantEnvelope grant = Envelope(std::move(raw));
  EXPECT_TRUE(Accept(grant));
  const std::string json = Context();
  EXPECT_EQ(SavedTitle(json), kTitle);
  EXPECT_EQ(json.find("SECRET_TOKEN"), std::string::npos);
  EXPECT_TRUE(session_->AllowsSaved(Doc(), true, session_->authority_for_testing(kProfile),
                                    "rev-1", Now()));
  EXPECT_FALSE(session_->AllowsSaved(Doc(), true, "v1:other:0", "rev-1", Now()));
  EXPECT_FALSE(session_->AllowsSaved(Doc(), true, session_->authority_for_testing(kProfile),
                                     grant.digest, Now()));
  EXPECT_FALSE(session_->AllowsSaved(
      Doc(), true, session_->authority_for_testing(kProfile), "rev-1",
      Now() + base::Hours(3)));
}

TEST_F(FeedFirstSessionTest, RejectsTamperWrongBindingAndUnqualifiedKeys) {
  GrantEnvelope grant = Envelope();
  grant.digest = DigestHex("tampered");
  EXPECT_FALSE(Accept(grant));

  grant = Envelope();
  grant.process_nonce = "00";
  EXPECT_FALSE(Accept(grant));
  grant = Envelope();
  grant.profile_nonce = "00";
  EXPECT_FALSE(Accept(grant));
  grant = Envelope();
  grant.epoch = grant.epoch + 1;
  EXPECT_FALSE(Accept(grant));
  grant = Envelope();
  grant.schema = 2;
  EXPECT_FALSE(Accept(grant));
  grant = Envelope();
  grant.expiry = Now() - base::Seconds(1);
  EXPECT_FALSE(Accept(grant));
  grant = Envelope();
  grant.installation_id = "other-install";
  EXPECT_FALSE(Accept(grant));
  grant = Envelope(ProjectionJson(kTitle, kMaxFeedCards + 1));
  EXPECT_FALSE(Accept(grant));
  EXPECT_EQ(SavedTitle(Context()), "");

  cipher_.key = {KeyKind::kPosixFallback, "v10"};
  SyncKey();
  EXPECT_FALSE(Accept(Envelope(ProjectionJson(kTitle), "v10")));
  cipher_.key = {KeyKind::kLocked, "locked"};
  SyncKey();
  EXPECT_FALSE(Accept(Envelope(ProjectionJson(kTitle), "locked")));
  cipher_.key = {KeyKind::kSecretPortal, "portal"};
  SyncKey();
  EXPECT_FALSE(Accept(Envelope(ProjectionJson(kTitle), "portal")));
  cipher_.key = {KeyKind::kDpapi, "dpapi"};
  SyncKey();
  EXPECT_FALSE(Accept(Envelope(ProjectionJson(kTitle), "dpapi")));
  cipher_.key = {KeyKind::kMock, "mock"};
  SyncKey();
  EXPECT_FALSE(Accept(Envelope(ProjectionJson(kTitle), "mock")));
  cipher_.key = {KeyKind::kMissing, ""};
  SyncKey();
  EXPECT_FALSE(Accept(Envelope()));
  EXPECT_EQ(cipher_.decrypts, 0);
}

TEST_F(FeedFirstSessionTest, KeyChangeDropsTheCopyWithoutDecrypting) {
  EXPECT_TRUE(Accept(Envelope()));
  cipher_.key = {KeyKind::kKWallet, "key-2"};
  EXPECT_FALSE(session_->AllowsSaved(Doc(), true, session_->authority_for_testing(kProfile),
                                     "rev-1", Now()));
  const StartupRecord* saved = store_.Find("profile-a");
  ASSERT_NE(saved, nullptr);
  EXPECT_TRUE(saved->ciphertext.empty());
  EXPECT_EQ(cipher_.decrypts, 0);
}

TEST_F(FeedFirstSessionTest, WriteFailureKeepsThePreviousRecordAndHidesTheView) {
  MemoryStartupStore memory;
  FailNextWrite store(&memory);
  FakeCipher cipher;
  cipher.key = {KeyKind::kKeychain, "key-1"};
  StartupSession session(&store, &cipher, "install-1", Nonce(5));
  session.Touch(kProfile, "profile-a");
  GrantEnvelope grant;
  grant.process_nonce = session.process_nonce();
  grant.installation_id = "install-1";
  grant.profile_nonce = session.profile_nonce_for_testing(kProfile);
  grant.scope = Scope{"ada", "studio"};
  grant.engine_session_generation = "boot-1";
  grant.epoch = session.epoch_for_testing(kProfile);
  grant.schema = kProjectionSchema;
  grant.expiry = Now() + base::Hours(2);
  grant.key_id = "key-1";
  grant.projection_json = ProjectionJson(kTitle);
  grant.digest = DigestHex(grant.projection_json);
  const uint64_t generation = session.publish_generation_for_testing(kProfile);
  ASSERT_TRUE(session.AcceptGrant(kProfile, grant, generation, Now()));
  const uint64_t disk_epoch = memory.Find("profile-a")->epoch;
  const std::string disk_cipher = memory.Find("profile-a")->ciphertext;
  store.fail_next = true;
  EXPECT_FALSE(session.SignOut(Doc(), true));
  EXPECT_TRUE(session.local_error_for_testing(kProfile));
  EXPECT_EQ(memory.Find("profile-a")->epoch, disk_epoch);
  EXPECT_EQ(memory.Find("profile-a")->ciphertext, disk_cipher);
  EXPECT_EQ(SavedTitle(session.ContextJson(Doc(), true, Now())), "");

  store.fail_next = true;
  StartupSession again(&store, &cipher, "install-1", Nonce(6));
  again.Touch(kProfile, "profile-a");
  ASSERT_TRUE(again.AcceptGrant(
      kProfile,
      [&] {
        GrantEnvelope next = grant;
        next.process_nonce = again.process_nonce();
        next.profile_nonce = again.profile_nonce_for_testing(kProfile);
        next.epoch = again.epoch_for_testing(kProfile);
        return next;
      }(),
      again.publish_generation_for_testing(kProfile), Now()));
  const uint64_t kept_epoch = memory.Find("profile-a")->epoch;
  store.fail_next = true;
  EXPECT_FALSE(again.ConfirmRevocation(kProfile));
  EXPECT_EQ(memory.Find("profile-a")->epoch, kept_epoch);
  EXPECT_FALSE(memory.Find("profile-a")->ciphertext.empty());

  StartupSession restarted(&memory, &cipher, "install-1", Nonce(8));
  restarted.Touch(kProfile, "profile-a");
  const std::string json = restarted.ContextJson(Doc(), true, Now());
  EXPECT_EQ(SavedTitle(json), "");
  EXPECT_EQ(json.find(kTitle), std::string::npos);
  EXPECT_EQ(cipher.decrypts, 0);
}

TEST_F(FeedFirstSessionTest, LateGrantCannotRepublish) {
  EXPECT_TRUE(Accept(Envelope()));
  EXPECT_EQ(SavedTitle(Context()), kTitle);
  GrantEnvelope late = Envelope();
  const uint64_t seen = session_->publish_generation_for_testing(kProfile);
  EXPECT_TRUE(session_->SignOut(Doc(), true));
  EXPECT_EQ(SavedTitle(Context()), "");
  EXPECT_FALSE(session_->AcceptGrant(kProfile, late, seen, Now()));
  const std::string json = Context();
  EXPECT_EQ(SavedTitle(json), "");
  EXPECT_EQ(json.find(kTitle), std::string::npos);
}

TEST_F(FeedFirstSessionTest, ScopeChangeRejectsTheOldGrant) {
  EXPECT_TRUE(Accept(Envelope()));
  EXPECT_TRUE(session_->ChangeScope(kProfile, Scope{"ada", "other"}));
  EXPECT_FALSE(session_->AllowsSaved(Doc(), true, session_->authority_for_testing(kProfile),
                                     "rev-1", Now()));
  GrantEnvelope next = Envelope();
  next.scope = Scope{"ada", "other"};
  EXPECT_TRUE(Accept(next));
  EXPECT_EQ(SavedTitle(Context()), kTitle);
}

TEST_F(FeedFirstSessionTest, LaunchClaimIsOnceAndVisible) {
  StartupDocument hidden = Doc();
  hidden.visible = false;
  EXPECT_FALSE(session_->ClaimLaunch(hidden, true));
  StartupDocument subframe = Doc();
  subframe.primary_main_frame = false;
  EXPECT_FALSE(session_->ClaimLaunch(subframe, true));
  StartupDocument otr = Doc();
  otr.off_the_record = true;
  EXPECT_FALSE(session_->ClaimLaunch(otr, true));
  StartupDocument evil = Doc("/home", "https://evil.example");
  EXPECT_FALSE(session_->ClaimLaunch(evil, true));
  StartupDocument query = Doc();
  query.query = "embed=1";
  EXPECT_FALSE(session_->ClaimLaunch(query, true));
  StartupDocument encoded = Doc();
  encoded.query = "%65mbed=1";
  EXPECT_FALSE(session_->ClaimLaunch(encoded, true));
  StartupDocument value = Doc();
  value.query = "note=embed";
  EXPECT_TRUE(session_->ClaimLaunch(value, true));
  StartupDocument reload = value;
  reload.navigation_id = 12;
  EXPECT_FALSE(session_->ClaimLaunch(reload, true));
  session_->Touch(kOtherProfile, "profile-b");
  StartupDocument other = Doc();
  other.profile_key = kOtherProfile;
  EXPECT_FALSE(session_->ClaimLaunch(other, true));
}

TEST_F(FeedFirstSessionTest, DevOriginStaysBehindTheDevSwitch) {
  EXPECT_FALSE(session_->ClaimLaunch(
      Doc("/feed/", "http://127.0.0.1:3002"), false));
  EXPECT_FALSE(session_->ClaimLaunch(
      Doc("/home", "http://user@127.0.0.1:3002"), true));
  EXPECT_FALSE(session_->ClaimLaunch(
      Doc("/home", "http://127.0.0.1"), true));
  EXPECT_FALSE(session_->ClaimLaunch(
      Doc("/home", "chrome-untrusted://magican-app.evil"), true));
  EXPECT_TRUE(session_->ClaimLaunch(
      Doc("/feed/", "http://localhost:3002"), true));
  EXPECT_FALSE(session_->SignOut(Doc("/settings", "https://evil.example"), true));
}

TEST_F(FeedFirstSessionTest, RetryChecksGenerationAndDocument) {
  session_->SetRecovery(kProfile, RecoveryState::kExhausted, "gen-7");
  EXPECT_FALSE(session_->Retry(Doc(), true, "gen-6"));
  EXPECT_FALSE(session_->Retry(Doc("/home", "https://evil.example"), true, "gen-7"));
  EXPECT_TRUE(session_->Retry(Doc(), true, "gen-7"));
  EXPECT_EQ(session_->recovery_for_testing(kProfile), RecoveryState::kStarting);
  EXPECT_NE(session_->generation_for_testing(kProfile), "gen-7");
  EXPECT_FALSE(session_->Retry(Doc(), true, "gen-7"));
  EXPECT_FALSE(session_->Retry(Doc(), true, session_->generation_for_testing(kProfile)));
}

TEST_F(FeedFirstSessionTest, RetireCredentialMatchesTheNotedBearer) {
  EXPECT_TRUE(Accept(Envelope()));
  session_->NoteBearer(kProfile, std::string("sekret"));
  EXPECT_FALSE(session_->RetireCredential(Doc(), true, "other"));
  EXPECT_TRUE(session_->AllowsSaved(Doc(), true, session_->authority_for_testing(kProfile),
                                    "rev-1", Now()));
  EXPECT_TRUE(session_->RetireCredential(Doc(), true, "sekret"));
  EXPECT_EQ(SavedTitle(Context()), "");
  EXPECT_FALSE(session_->RetireCredential(Doc(), true, "sekret"));
}

TEST_F(FeedFirstSessionTest, EmptyInstallationAndForgottenProfileDoNotGrant) {
  StartupSession closed(&store_, &cipher_, "", Nonce(2));
  closed.Touch(kProfile, "profile-b");
  GrantEnvelope grant = Envelope();
  grant.installation_id = "";
  grant.profile_nonce = closed.profile_nonce_for_testing(kProfile);
  grant.process_nonce = closed.process_nonce();
  grant.epoch = closed.epoch_for_testing(kProfile);
  EXPECT_FALSE(closed.AcceptGrant(
      kProfile, grant, closed.publish_generation_for_testing(kProfile), Now()));

  EXPECT_TRUE(Accept(Envelope()));
  session_->ForgetProfile(kProfile);
  session_->Touch(kProfile, "profile-a");
  EXPECT_EQ(SavedTitle(Context()), "");
}

TEST_F(FeedFirstSessionTest, SettingsCanSignOutAndOrdinaryPathsDoNotRead) {
  EXPECT_TRUE(Accept(Envelope()));
  EXPECT_TRUE(session_->ContextJson(Doc("/settings"), true, Now()).empty());
  EXPECT_FALSE(session_->ClaimLaunch(Doc("/today"), true));
  EXPECT_TRUE(session_->SignOut(Doc("/settings"), true));
  EXPECT_EQ(SavedTitle(Context()), "");
}

TEST_F(FeedFirstSessionTest, ModeDefaultsToWorkUntilSet) {
  const std::string before = Context();
  EXPECT_NE(before.find("\"work\""), std::string::npos);
  session_->SetMode(kProfile, DisplayMode::kLite);
  EXPECT_NE(Context().find("\"lite\""), std::string::npos);
}

TEST_F(FeedFirstSessionTest, QualifiedLinuxKeyCanGrant) {
  cipher_.key = {KeyKind::kSecretService, "secret-service"};
  SyncKey();
  EXPECT_TRUE(Accept(Envelope(ProjectionJson(kTitle), "secret-service")));
  EXPECT_EQ(SavedTitle(Context()), kTitle);
  cipher_.key = {KeyKind::kKWallet, "kwallet"};
  SyncKey();
  EXPECT_TRUE(Accept(Envelope(ProjectionJson(kTitle), "kwallet")));
  EXPECT_EQ(SavedTitle(Context()), kTitle);
}

}  // namespace
}  // namespace magican::startup
