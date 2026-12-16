// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/startup_session.h"

#include <array>
#include <string>
#include <vector>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/startup/startup_exchange.h"
#include "chrome/browser/magican/startup/workspace_sign_in_path.h"
#include "chrome/common/magican_ui_origin.h"
#include "crypto/hash.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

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

  std::string Handle() {
    return session_->display_handle_for_testing(kProfile);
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
  EXPECT_EQ(json.find(restarted.process_nonce()), std::string::npos);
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
  EXPECT_EQ(json.find(session_->process_nonce()), std::string::npos);
  EXPECT_EQ(json.find(session_->authority_for_testing(kProfile)),
            std::string::npos);
  EXPECT_TRUE(session_->AllowsSaved(Doc(), true, Handle(), "rev-1", Now()));
  EXPECT_FALSE(session_->AllowsSaved(Doc(), true, "v1:other:0", "rev-1", Now()));
  EXPECT_FALSE(session_->AllowsSaved(Doc(), true,
                                     session_->authority_for_testing(kProfile),
                                     "rev-1", Now()));
  EXPECT_FALSE(session_->AllowsSaved(Doc(), true, session_->process_nonce(),
                                     "rev-1", Now()));
  EXPECT_FALSE(
      session_->AllowsSaved(Doc(), true, Handle(), grant.digest, Now()));
  EXPECT_FALSE(session_->AllowsSaved(Doc(), true, Handle(), "rev-1",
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
  EXPECT_FALSE(
      session_->AllowsSaved(Doc(), true, Handle(), "rev-1", Now()));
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

TEST_F(FeedFirstSessionTest, LiveBearerTagChangesOnlyWithTheGrant) {
  const auto first = crypto::hash::Sha256("first-test-session");
  const auto next = crypto::hash::Sha256("next-test-session");
  auto grant = Envelope();
  grant.expiry = base::Time::Now() + base::Hours(1);

  session_->NoteBearer(kProfile, "first-test-session");
  EXPECT_FALSE(session_->MatchesSessionBearerTag(kProfile, first));
  ASSERT_TRUE(Accept(grant));
  const auto authority = session_->SessionAuthority(kProfile);
  ASSERT_TRUE(authority);
  EXPECT_TRUE(session_->MatchesSessionBearerTag(kProfile, first));
  EXPECT_FALSE(session_->MatchesSessionBearerTag(kOtherProfile, first));

  session_->NoteBearer(kProfile, "next-test-session");
  EXPECT_FALSE(session_->MatchesSessionBearerTag(kProfile, next));
  EXPECT_TRUE(session_->MatchesSessionBearerTag(kProfile, first));
  ASSERT_TRUE(Accept(grant));
  EXPECT_EQ(session_->SessionAuthority(kProfile), authority);
  EXPECT_FALSE(session_->MatchesSessionBearerTag(kProfile, first));
  EXPECT_TRUE(session_->MatchesSessionBearerTag(kProfile, next));

  ASSERT_TRUE(session_->ConfirmRevocation(kProfile));
  EXPECT_FALSE(session_->MatchesSessionBearerTag(kProfile, next));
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
  const std::string before = Handle();
  EXPECT_TRUE(session_->ChangeScope(kProfile, Scope{"ada", "other"}));
  EXPECT_NE(Handle(), before);
  EXPECT_FALSE(session_->AllowsSaved(Doc(), true, before, "rev-1", Now()));
  EXPECT_FALSE(session_->AllowsSaved(Doc(), true, Handle(), "rev-1", Now()));
  GrantEnvelope next = Envelope();
  next.scope = Scope{"ada", "other"};
  EXPECT_TRUE(Accept(next));
  EXPECT_EQ(SavedTitle(Context()), kTitle);
  EXPECT_TRUE(session_->AllowsSaved(Doc(), true, Handle(), "rev-1", Now()));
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

TEST_F(FeedFirstSessionTest, ConnectionRetryOnlyForCurrentPackagedAcquisition) {
  session_->RequireNativeCustody(kProfile);
  ASSERT_TRUE(session_->TryStartNativeAcquisition(kProfile));
  const uint64_t attempt = session_->exchange_attempt_id(kProfile);
  session_->SetConnectionRetry(kProfile, attempt - 1, 1, 5);
  EXPECT_EQ(Context().find("connectionRetry"), std::string::npos);
  session_->SetConnectionRetry(kProfile, attempt, 2, 5);
  auto context = base::JSONReader::ReadDict(Context(), base::JSON_PARSE_RFC);
  ASSERT_TRUE(context);
  const auto* retry = context->FindDict("connectionRetry");
  ASSERT_TRUE(retry);
  EXPECT_EQ(retry->FindInt("number"), 2);
  EXPECT_EQ(retry->FindInt("limit"), 5);
  EXPECT_EQ(Context(Doc("/home", "http://localhost:3002"))
                .find("connectionRetry"),
            std::string::npos);
  session_->SetAcquisitionState(kProfile,
                                StartupSession::AcquisitionState::kRetry);
  EXPECT_EQ(Context().find("connectionRetry"), std::string::npos);
}

TEST_F(FeedFirstSessionTest, KeyRotationSettlesConnectingBeforeTheAttemptMoves) {
  using State = StartupSession::AcquisitionState;
  session_->RequireNativeCustody(kProfile);
  ASSERT_TRUE(session_->TryStartNativeAcquisition(kProfile));
  const auto attempt = session_->exchange_attempt_id(kProfile);
  EXPECT_EQ(session_->acquisition_state(kProfile), State::kConnecting);
  cipher_.key = {KeyKind::kKeychain, "key-2"};
  SyncKey();
  EXPECT_EQ(session_->acquisition_state(kProfile), State::kRetry);
  EXPECT_GT(session_->exchange_attempt_id(kProfile), attempt);
  session_->FinishExchangeAttempt(kProfile, attempt);
  EXPECT_EQ(session_->acquisition_state(kProfile), State::kRetry);
  session_->SetAcquisitionState(kProfile, State::kIdle);
  EXPECT_TRUE(session_->TryStartNativeAcquisition(kProfile));
  const auto restarted = session_->exchange_attempt_id(kProfile);
  EXPECT_EQ(session_->acquisition_state(kProfile), State::kConnecting);
  session_->FinishExchangeAttempt(kProfile, attempt);
  EXPECT_EQ(session_->acquisition_state(kProfile), State::kConnecting);
  EXPECT_EQ(session_->exchange_attempt_id(kProfile), restarted);
}

TEST_F(FeedFirstSessionTest, KeyRotationLeavesIdleAndSignInUntouched) {
  using State = StartupSession::AcquisitionState;
  session_->RequireNativeCustody(kProfile);
  const auto idle_attempt = session_->exchange_attempt_id(kProfile);
  cipher_.key = {KeyKind::kKeychain, "key-2"};
  SyncKey();
  EXPECT_EQ(session_->acquisition_state(kProfile), State::kIdle);
  EXPECT_GT(session_->exchange_attempt_id(kProfile), idle_attempt);
  session_->SetAcquisitionState(kProfile, State::kSignIn);
  const auto sign_in_attempt = session_->exchange_attempt_id(kProfile);
  cipher_.key = {KeyKind::kKeychain, "key-3"};
  SyncKey();
  EXPECT_EQ(session_->acquisition_state(kProfile), State::kSignIn);
  EXPECT_GT(session_->exchange_attempt_id(kProfile), sign_in_attempt);
}

TEST_F(FeedFirstSessionTest, ExpiredAcquisitionKeepsTheExistingWebSignInCue) {
  using State = StartupSession::AcquisitionState;
  session_->RequireNativeCustody(kProfile);
  session_->SetAcquisitionState(kProfile, State::kSignInAgain);
  EXPECT_EQ(session_->acquisition_state(kProfile), State::kSignInAgain);
  EXPECT_EQ(session_->acquisition_state(kOtherProfile), State::kIdle);
  const auto context = base::JSONReader::ReadDict(Context(), base::JSON_PARSE_RFC);
  ASSERT_TRUE(context);
  ASSERT_TRUE(context->FindString("acquisition"));
  EXPECT_EQ(*context->FindString("acquisition"), "sign-in");
  session_->SetAcquisitionState(kProfile, State::kIdle);
  EXPECT_EQ(session_->acquisition_state(kProfile), State::kIdle);
}

TEST_F(FeedFirstSessionTest, ExpiredGrantSwitchesToSignInAgainWithoutRetire) {
  using State = StartupSession::AcquisitionState;
  session_->RequireNativeCustody(kProfile);
  auto grant = Envelope();
  grant.expiry = base::Time::Now() + base::Hours(1);
  ASSERT_TRUE(Accept(grant));
  const auto generation = session_->publish_generation_for_testing(kProfile);
  const auto epoch = session_->epoch_for_testing(kProfile);
  EXPECT_EQ(session_->acquisition_state(kProfile), State::kIdle);
  ASSERT_TRUE(session_->GrantExpiry(kProfile));
  EXPECT_EQ(*session_->GrantExpiry(kProfile), grant.expiry);
  const auto before = grant.expiry - base::Seconds(1);
  EXPECT_FALSE(session_->NoteGrantClock(kProfile, before));
  EXPECT_EQ(session_->acquisition_state(kProfile), State::kIdle);
  ASSERT_TRUE(session_->GrantExpiry(kProfile));
  EXPECT_GT(*session_->GrantExpiry(kProfile), before);

  EXPECT_TRUE(session_->NoteGrantClock(kProfile, grant.expiry));
  EXPECT_EQ(session_->acquisition_state(kProfile), State::kSignInAgain);
  EXPECT_FALSE(session_->GrantExpiry(kProfile));
  EXPECT_FALSE(
      session_->NoteGrantClock(kProfile, grant.expiry + base::Hours(1)));
  EXPECT_FALSE(session_->GrantExpiry(kProfile));
  EXPECT_EQ(session_->publish_generation_for_testing(kProfile), generation);
  EXPECT_EQ(session_->epoch_for_testing(kProfile), epoch);
  EXPECT_EQ(session_->acquisition_state(kOtherProfile), State::kIdle);
  const auto context =
      base::JSONReader::ReadDict(Context(), base::JSON_PARSE_RFC);
  ASSERT_TRUE(context);
  ASSERT_TRUE(context->FindString("acquisition"));
  EXPECT_EQ(*context->FindString("acquisition"), "sign-in");
}

TEST_F(FeedFirstSessionTest, GrantClockLeavesConnectingAndUnsignedProfiles) {
  using State = StartupSession::AcquisitionState;
  auto grant = Envelope();
  grant.expiry = Now() + base::Minutes(30);
  ASSERT_TRUE(Accept(grant));
  EXPECT_FALSE(session_->NoteGrantClock(
      kProfile, base::Time::Now() + base::Days(4000)));
  EXPECT_EQ(session_->acquisition_state(kProfile), State::kIdle);
  EXPECT_FALSE(session_->GrantExpiry(kProfile));

  session_->RequireNativeCustody(kProfile);
  ASSERT_TRUE(session_->TryStartNativeAcquisition(kProfile));
  EXPECT_EQ(session_->acquisition_state(kProfile), State::kConnecting);
  EXPECT_FALSE(session_->NoteGrantClock(
      kProfile, base::Time::Now() + base::Days(4000)));
  EXPECT_EQ(session_->acquisition_state(kProfile), State::kConnecting);
  EXPECT_FALSE(session_->GrantExpiry(kProfile));
}

TEST_F(FeedFirstSessionTest, FirstQualifyingKeyDoesNotRetireALiveAttempt) {
  using State = StartupSession::AcquisitionState;
  cipher_.key = {KeyKind::kMissing, ""};
  session_->Touch(kOtherProfile, "profile-b");
  session_->RequireNativeCustody(kOtherProfile);
  ASSERT_TRUE(session_->TryStartNativeAcquisition(kOtherProfile));
  const auto attempt = session_->exchange_attempt_id(kOtherProfile);
  EXPECT_EQ(session_->acquisition_state(kOtherProfile), State::kConnecting);
  cipher_.key = {KeyKind::kKeychain, "key-1"};
  (void)session_->authority_for_testing(kOtherProfile);
  EXPECT_EQ(session_->exchange_attempt_id(kOtherProfile), attempt);
  EXPECT_EQ(session_->acquisition_state(kOtherProfile), State::kConnecting);
  cipher_.key = {KeyKind::kKeychain, "key-2"};
  (void)session_->authority_for_testing(kOtherProfile);
  EXPECT_EQ(session_->acquisition_state(kOtherProfile), State::kRetry);
  EXPECT_GT(session_->exchange_attempt_id(kOtherProfile), attempt);
}

TEST_F(FeedFirstSessionTest, PackagedAcquisitionWaitsForPriorAttemptToSettle) {
  using State = StartupSession::AcquisitionState;
  EXPECT_TRUE(session_->TryStartNativeAcquisition(kProfile));
  const auto attempt = session_->exchange_attempt_id(kProfile);
  EXPECT_FALSE(session_->TryStartNativeAcquisition(kProfile));
  session_->SetAcquisitionState(kProfile, State::kRetry);
  EXPECT_FALSE(session_->TryStartNativeAcquisition(kProfile));
  session_->FinishExchangeAttempt(kProfile, attempt);
  EXPECT_FALSE(session_->TryStartNativeAcquisition(kProfile));
  session_->SetAcquisitionState(kProfile, State::kIdle);
  EXPECT_TRUE(session_->TryStartNativeAcquisition(kProfile));
  EXPECT_GT(session_->exchange_attempt_id(kProfile), attempt);
}

TEST_F(FeedFirstSessionTest, NativeReplacementFencesThePreviousEnginePair) {
  ASSERT_TRUE(Accept(Envelope()));
  const auto previous = session_->profile_nonce_for_testing(kProfile);
  const auto epoch = session_->publish_generation_for_testing(kProfile);
  session_->FenceNativeCredentials(kProfile);
  EXPECT_TRUE(previous != session_->profile_nonce_for_testing(kProfile));
  EXPECT_GT(session_->publish_generation_for_testing(kProfile), epoch);
  EXPECT_FALSE(session_->VerifiedScope(kProfile));
}

TEST_F(FeedFirstSessionTest, RetireCredentialMatchesTheNotedBearer) {
  EXPECT_TRUE(Accept(Envelope()));
  session_->NoteBearer(kProfile, std::string("sekret"));
  EXPECT_FALSE(session_->RetireCredential(Doc(), true, "other"));
  EXPECT_TRUE(session_->AllowsSaved(Doc(), true, Handle(), "rev-1", Now()));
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

TEST_F(FeedFirstSessionTest, OtherAppPagesReadOnlyTheLoomReservation) {
  EXPECT_EQ(ClassifyFeedRead(Doc("/home"), true), FeedReadKind::kSession);
  EXPECT_EQ(ClassifyFeedRead(Doc("/feed"), true), FeedReadKind::kSession);
  EXPECT_EQ(ClassifyFeedRead(Doc("/work"), true), FeedReadKind::kReservation);
  EXPECT_EQ(ClassifyFeedRead(Doc("/thread"), true), FeedReadKind::kReservation);
  EXPECT_EQ(ClassifyFeedRead(Doc("/settings"), true), FeedReadKind::kReservation);
  auto denied = Doc("/work");
  denied.off_the_record = true;
  EXPECT_EQ(ClassifyFeedRead(denied, true), FeedReadKind::kDenied);
  auto foreign = Doc("/work", "https://example.invalid");
  EXPECT_EQ(ClassifyFeedRead(foreign, true), FeedReadKind::kDenied);
  EXPECT_TRUE(session_->ContextJson(Doc("/work"), true, Now()).empty());

  const auto reserved =
      base::JSONReader::ReadDict(LoomReservationJson(true), base::JSON_PARSE_RFC);
  ASSERT_TRUE(reserved);
  EXPECT_TRUE(reserved->FindBool("nativeLeftLoom").value_or(false));
  EXPECT_EQ(reserved->Find("scope"), nullptr);
  EXPECT_EQ(reserved->Find("saved"), nullptr);
  EXPECT_EQ(reserved->Find("authority"), nullptr);
  EXPECT_EQ(reserved->Find("mode"), nullptr);

  const auto open =
      base::JSONReader::ReadDict(LoomReservationJson(false), base::JSON_PARSE_RFC);
  ASSERT_TRUE(open);
  EXPECT_FALSE(open->FindBool("nativeLeftLoom").value_or(true));
}

TEST_F(FeedFirstSessionTest, NativeComposerOwnershipComesFromTheReadingDocument) {
  auto with_composer = Doc();
  with_composer.native_composer = true;
  const auto owned =
      base::JSONReader::ReadDict(Context(with_composer), base::JSON_PARSE_RFC);
  ASSERT_TRUE(owned);
  EXPECT_TRUE(owned->FindBool("nativeComposer").value_or(false));

  const auto absent =
      base::JSONReader::ReadDict(Context(Doc()), base::JSON_PARSE_RFC);
  ASSERT_TRUE(absent);
  EXPECT_EQ(absent->Find("nativeComposer"), nullptr);
}

TEST_F(FeedFirstSessionTest, LeftLoomReservationComesFromTheReadingDocument) {
  auto with_loom = Doc();
  with_loom.native_left_loom = true;
  const auto hosted =
      base::JSONReader::ReadDict(Context(with_loom), base::JSON_PARSE_RFC);
  ASSERT_TRUE(hosted);
  EXPECT_TRUE(hosted->FindBool("nativeLeftLoom").value_or(false));

  const auto fallback =
      base::JSONReader::ReadDict(Context(Doc()), base::JSON_PARSE_RFC);
  ASSERT_TRUE(fallback);
  EXPECT_FALSE(fallback->FindBool("nativeLeftLoom").value_or(true));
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

std::string Hex64(char digit) { return std::string(64, digit); }

GrantEnvelope WireGrant(StartupSession* session,
                        std::string json,
                        std::string engine_key,
                        std::string generation,
                        std::string install) {
  GrantEnvelope grant;
  grant.process_nonce = session->process_nonce();
  grant.installation_id = std::move(install);
  grant.profile_nonce = session->profile_nonce_for_testing(kProfile);
  grant.scope = Scope{"ada", "studio"};
  grant.engine_session_generation = std::move(generation);
  grant.epoch = session->epoch_for_testing(kProfile);
  grant.schema = kProjectionSchema;
  grant.expiry = Now() + base::Hours(2);
  grant.key_id = "key-1";
  grant.engine_key_id = std::move(engine_key);
  grant.mac = Hex64('c');
  grant.boot_id = "boot-1";
  grant.digest = DigestHex(json);
  grant.projection_json = std::move(json);
  return grant;
}

std::string CamelHttp(const GrantEnvelope& grant) {
  const int expiry =
      static_cast<int>((grant.expiry - base::Time::UnixEpoch()).InSeconds());
  base::DictValue scope;
  scope.Set("principal", grant.scope.principal);
  scope.Set("workspace", grant.scope.workspace);
  base::DictValue envelope;
  envelope.Set("digest", grant.digest);
  envelope.Set("browserEpoch", static_cast<int>(grant.epoch));
  envelope.Set("profileNonce", grant.profile_nonce);
  envelope.Set("processNonce", grant.process_nonce);
  envelope.Set("bootId", grant.boot_id);
  envelope.Set("installId", grant.installation_id);
  envelope.Set("principal", grant.scope.principal);
  envelope.Set("workspace", grant.scope.workspace);
  envelope.Set("schema", grant.schema);
  envelope.Set("sessionGeneration", grant.engine_session_generation);
  envelope.Set("expiresAtUnix", expiry);
  envelope.Set("keyId", grant.key_id);
  envelope.Set("engineKeyId", grant.engine_key_id);
  envelope.Set("projectionJson", grant.projection_json);
  envelope.Set("mac", grant.mac);
  envelope.Set("scope", std::move(scope));
  return "{\"grant\":" + base::WriteJson(envelope).value_or(std::string()) + "}";
}

class FakeSessionSource : public credential::SessionSource {
 public:
  // ParseStored requires version 1. A blob without it is not a session.
  std::string item =
      "{\"version\":1,\"origin\":\"http://127.0.0.1:3002\","
      "\"token\":\"sekret-token\"}";

  base::expected<std::optional<std::string>, std::string> Read(
      std::string_view,
      std::string_view) override {
    return std::optional<std::string>(item);
  }

  base::expected<std::optional<std::string>, std::string> Authorize(
      std::string_view,
      std::string_view) override {
    return std::optional<std::string>();
  }
};

class FakeGrantTransport : public credential::FetchTransport {
 public:
  int sends = 0;
  std::string authorization;
  std::string feed_first;
  std::string url;
  std::string body;
  bool fail_send = false;
  int status_code = 200;
  std::string response = R"({"grant":null})";

  base::expected<credential::InboundHttp, std::string> Send(
      const credential::OutboundHttp& request) override {
    ++sends;
    url = request.url;
    body = request.body;
    authorization.clear();
    feed_first.clear();
    for (const auto& header : request.headers) {
      if (header.first == "authorization") {
        authorization = header.second;
      } else if (header.first == "x-magican-feed-first") {
        feed_first = header.second;
      }
    }
    if (fail_send) {
      return base::unexpected(std::string("down"));
    }
    credential::InboundHttp http;
    http.status = status_code;
    http.body = response;
    return http;
  }
};

class MapKeyStore : public PlatformKeyStore {
 public:
  KeyReadResult Read() override {
    KeyReadResult result;
    if (fail_read) {
      result.kind = KeyReadKind::kError;
      return result;
    }
    if (!value) {
      result.kind = KeyReadKind::kMissing;
      return result;
    }
    result.kind = KeyReadKind::kValue;
    result.value = *value;
    return result;
  }

  bool Write(std::string_view hex_key) override {
    if (!write_ok) {
      return false;
    }
    value = std::string(hex_key);
    return true;
  }

  std::optional<std::string> value;
  bool write_ok = true;
  bool fail_read = false;
};

TEST_F(FeedFirstSessionTest, RendererSeesAHandleAndNotTheProcessNonce) {
  EXPECT_TRUE(Accept(Envelope()));
  const std::string nonce = session_->process_nonce();
  const std::string internal = session_->authority_for_testing(kProfile);
  const std::string handle = Handle();
  const std::string json = Context();
  EXPECT_EQ(handle.find(nonce), std::string::npos);
  EXPECT_EQ(json.find(nonce), std::string::npos);
  EXPECT_EQ(json.find(internal), std::string::npos);
  EXPECT_NE(json.find(handle), std::string::npos);
  EXPECT_TRUE(session_->AllowsSaved(Doc(), true, handle, "rev-1", Now()));
  EXPECT_FALSE(session_->AllowsSaved(Doc(), true, nonce, "rev-1", Now()));
  EXPECT_FALSE(session_->AllowsSaved(Doc(), true, internal, "rev-1", Now()));
  EXPECT_TRUE(session_->SignOut(Doc(), true));
  EXPECT_NE(Handle(), handle);
  EXPECT_EQ(Context().find(nonce), std::string::npos);
  EXPECT_FALSE(session_->AllowsSaved(Doc(), true, handle, "rev-1", Now()));
}

TEST_F(FeedFirstSessionTest, OfflineExchangeFollowsTheProductionDefault) {
  EXPECT_TRUE(session_->offline_grants_enabled());
  EXPECT_TRUE(session_->TryStartExchange(kProfile));
  EXPECT_FALSE(session_->TryStartExchange(kProfile));
  session_->FinishExchange(kProfile);
  EXPECT_TRUE(session_->TryStartExchange(kProfile));
  session_->FinishExchange(kProfile);
  EXPECT_FALSE(session_->TryStartExchange(kProfile));
  session_->SetOfflineGrantsForTesting(false);
  EXPECT_FALSE(session_->offline_grants_enabled());
  session_->Touch(kOtherProfile, "profile-b");
  EXPECT_FALSE(session_->TryStartExchange(kOtherProfile));
}

TEST_F(FeedFirstSessionTest, GrantRequestCarriesTheBrowserKeyId) {
  const StartupSession::OfflineGrantAttempt attempt =
      session_->PrepareOfflineGrantAttempt(kProfile);
  EXPECT_TRUE(attempt.ready);
  EXPECT_NE(attempt.body.find("\"keyId\":\"key-1\""), std::string::npos);
  EXPECT_EQ(attempt.body.find("principal"), std::string::npos);
  EXPECT_EQ(attempt.body.find("workspace"), std::string::npos);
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

TEST_F(FeedFirstSessionTest, CamelCaseGrantPublishesTheSavedView) {
  std::string raw = ProjectionJson(kTitle);
  raw.insert(1, "\"token\":\"SECRET_TOKEN\",");
  const GrantEnvelope wire =
      WireGrant(session_.get(), std::move(raw), Hex64('a'), "gen-a", "install-1");
  EXPECT_EQ(session_->CompleteOfflineGrant(
                kProfile, session_->publish_generation_for_testing(kProfile),
                CamelHttp(wire), Now()),
            StartupSession::GrantConsumeResult::kPublished);
  const std::string json = Context();
  EXPECT_EQ(SavedTitle(json), kTitle);
  EXPECT_EQ(json.find("SECRET_TOKEN"), std::string::npos);
  EXPECT_EQ(session_->engine_key_id_for_testing(kProfile), Hex64('a'));
  EXPECT_EQ(session_->mac_for_testing(kProfile), Hex64('c'));
  EXPECT_EQ(session_->engine_session_generation_for_testing(kProfile), "gen-a");
  EXPECT_EQ(session_->generation_for_testing(kProfile), "0");
  const StartupRecord* saved = store_.Find("profile-a");
  ASSERT_NE(saved, nullptr);
  EXPECT_EQ(saved->ciphertext.find(kTitle), std::string::npos);
}

TEST_F(FeedFirstSessionTest, WrongDigestAndEmptyMacDoNotPublish) {
  GrantEnvelope wire =
      WireGrant(session_.get(), ProjectionJson(kTitle), Hex64('a'), "gen-a",
                "install-1");
  wire.digest = Hex64('b');
  const uint64_t epoch = session_->epoch_for_testing(kProfile);
  EXPECT_EQ(session_->CompleteOfflineGrant(
                kProfile, session_->publish_generation_for_testing(kProfile),
                CamelHttp(wire), Now()),
            StartupSession::GrantConsumeResult::kRejected);
  EXPECT_EQ(SavedTitle(Context()), "");
  EXPECT_EQ(session_->epoch_for_testing(kProfile), epoch);

  wire = WireGrant(session_.get(), ProjectionJson(kTitle), Hex64('a'), "gen-a",
                   "install-1");
  wire.mac.clear();
  EXPECT_EQ(session_->ConsumeAuthenticatedGrant(
                kProfile, wire,
                session_->publish_generation_for_testing(kProfile), Now()),
            StartupSession::GrantConsumeResult::kRejected);
  EXPECT_EQ(ParseGrantBody(R"({"grant":null})").kind, GrantBodyKind::kWithheld);
  EXPECT_EQ(session_->CompleteOfflineGrant(
                kProfile, session_->publish_generation_for_testing(kProfile),
                R"({"grant":null})", Now()),
            StartupSession::GrantConsumeResult::kWithheld);
  EXPECT_EQ(session_->epoch_for_testing(kProfile), epoch);
  wire = WireGrant(session_.get(), ProjectionJson(kTitle), Hex64('a'), "gen-a",
                   "install-1");
  std::string disagreed = CamelHttp(wire);
  const size_t key_at = disagreed.find("\"keyId\":\"key-1\"");
  ASSERT_NE(key_at, std::string::npos);
  disagreed.insert(key_at, "\"key_id\":\"other-key\",");
  EXPECT_EQ(ParseGrantBody(disagreed).kind, GrantBodyKind::kMalformed);
  disagreed = CamelHttp(wire);
  const size_t engine_at = disagreed.find("\"engineKeyId\":");
  ASSERT_NE(engine_at, std::string::npos);
  disagreed.insert(engine_at,
                   "\"engine_key_id\":\"" + Hex64('b') + "\",");
  EXPECT_EQ(ParseGrantBody(disagreed).kind, GrantBodyKind::kMalformed);
  const GrantBody parsed = ParseGrantBody(CamelHttp(wire));
  EXPECT_EQ(parsed.kind, GrantBodyKind::kGrant);
  EXPECT_EQ(parsed.envelope.key_id, "key-1");
  EXPECT_EQ(parsed.envelope.engine_key_id, Hex64('a'));

  wire = WireGrant(session_.get(), ProjectionJson(kTitle), Hex64('a'), "gen-a",
                   "install-1");
  wire.key_id = "other-key";
  EXPECT_EQ(session_->ConsumeAuthenticatedGrant(
                kProfile, wire,
                session_->publish_generation_for_testing(kProfile), Now()),
            StartupSession::GrantConsumeResult::kRejected);
  EXPECT_EQ(session_->epoch_for_testing(kProfile), epoch);
  EXPECT_EQ(SavedTitle(Context()), "");
}

TEST_F(FeedFirstSessionTest, SessionGenerationChangeRetiresAndRefusesTheBody) {
  const GrantEnvelope first =
      WireGrant(session_.get(), ProjectionJson(kTitle), Hex64('a'), "gen-a",
                "install-1");
  ASSERT_EQ(session_->ConsumeAuthenticatedGrant(
                kProfile, first,
                session_->publish_generation_for_testing(kProfile), Now()),
            StartupSession::GrantConsumeResult::kPublished);
  const uint64_t epoch = session_->epoch_for_testing(kProfile);
  GrantEnvelope next = first;
  next.engine_session_generation = "gen-b";
  next.epoch = epoch;
  EXPECT_EQ(session_->ConsumeAuthenticatedGrant(
                kProfile, next,
                session_->publish_generation_for_testing(kProfile), Now()),
            StartupSession::GrantConsumeResult::kRetired);
  EXPECT_GT(session_->epoch_for_testing(kProfile), epoch);
  EXPECT_EQ(SavedTitle(Context()), "");
  next.epoch = session_->epoch_for_testing(kProfile);
  EXPECT_EQ(session_->ConsumeAuthenticatedGrant(
                kProfile, next,
                session_->publish_generation_for_testing(kProfile), Now()),
            StartupSession::GrantConsumeResult::kPublished);
  EXPECT_EQ(session_->engine_session_generation_for_testing(kProfile), "gen-b");
}

TEST_F(FeedFirstSessionTest, DifferentInstallIdRetiresAndRefusesTheBody) {
  const GrantEnvelope first =
      WireGrant(session_.get(), ProjectionJson(kTitle), Hex64('a'), "gen-a",
                "install-1");
  ASSERT_EQ(session_->ConsumeAuthenticatedGrant(
                kProfile, first,
                session_->publish_generation_for_testing(kProfile), Now()),
            StartupSession::GrantConsumeResult::kPublished);
  GrantEnvelope next = first;
  next.installation_id = "install-2";
  next.epoch = session_->epoch_for_testing(kProfile);
  EXPECT_EQ(session_->ConsumeAuthenticatedGrant(
                kProfile, next,
                session_->publish_generation_for_testing(kProfile), Now()),
            StartupSession::GrantConsumeResult::kRetired);
  EXPECT_EQ(session_->installation_id_for_testing(), "install-2");
  EXPECT_EQ(SavedTitle(Context()), "");
  EXPECT_EQ(session_->ConsumeAuthenticatedGrant(
                kProfile, next,
                session_->publish_generation_for_testing(kProfile), Now()),
            StartupSession::GrantConsumeResult::kRejected);
}

TEST_F(FeedFirstSessionTest, FirstInstallIdPinsWithoutRetiring) {
  MemoryStartupStore store;
  FakeCipher cipher;
  StartupSession session(&store, &cipher, "", Nonce(3));
  session.Touch(kProfile, "profile-c");
  const uint64_t epoch = session.epoch_for_testing(kProfile);
  GrantEnvelope grant =
      WireGrant(&session, ProjectionJson(kTitle), Hex64('d'), "gen-a",
                "install-9");
  EXPECT_EQ(session.ConsumeAuthenticatedGrant(
                kProfile, grant, session.publish_generation_for_testing(kProfile),
                Now()),
            StartupSession::GrantConsumeResult::kPublished);
  EXPECT_EQ(session.epoch_for_testing(kProfile), epoch);
  EXPECT_EQ(session.installation_id_for_testing(), "install-9");
  EXPECT_EQ(SavedTitle(session.ContextJson(Doc(), true, Now())), kTitle);
}

TEST_F(FeedFirstSessionTest, EngineKeyChangeRetiresTheOldView) {
  const GrantEnvelope first =
      WireGrant(session_.get(), ProjectionJson(kTitle), Hex64('a'), "gen-a",
                "install-1");
  ASSERT_EQ(session_->ConsumeAuthenticatedGrant(
                kProfile, first,
                session_->publish_generation_for_testing(kProfile), Now()),
            StartupSession::GrantConsumeResult::kPublished);
  GrantEnvelope next = first;
  next.engine_key_id = Hex64('b');
  next.epoch = session_->epoch_for_testing(kProfile);
  EXPECT_EQ(session_->ConsumeAuthenticatedGrant(
                kProfile, next,
                session_->publish_generation_for_testing(kProfile), Now()),
            StartupSession::GrantConsumeResult::kRetired);
  EXPECT_EQ(SavedTitle(Context()), "");
  EXPECT_TRUE(session_->engine_key_id_for_testing(kProfile).empty());
}

TEST_F(FeedFirstSessionTest, DocumentClaimUsesNavigationIdAndNoReferer) {
  const char* kProcess = "process-nonce-0001";
  const char* kProfileNonce = "profile-nonce-0001";
  StartupDocument document = Doc();
  document.query = "?view=goals";
  const std::optional<DocumentClaim> claim = MintDocumentClaim(
      document, true, "ada", "studio", kProcess, kProfileNonce, "req-1", "do",
      "open the notes");
  ASSERT_TRUE(claim);
  EXPECT_EQ(claim->source, "chrome-untrusted://magican-app/home?view=goals");
  EXPECT_EQ(claim->navigation_id, "11");
  EXPECT_EQ(claim->query, "view=goals");
  const std::string json = DocumentClaimJson(*claim);
  EXPECT_EQ(json.find("nav:"), std::string::npos);
  EXPECT_EQ(json.find("\"source\""), std::string::npos);
  EXPECT_EQ(json.find("approvalProof"), std::string::npos);
  EXPECT_EQ(json.find("\"lease\""), std::string::npos);
  DocumentClaim proved = *claim;
  proved.approval_proof = "l1-0123456789abcdef0123456789abcdef";
  const std::string proved_json = DocumentClaimJson(proved);
  EXPECT_NE(proved_json.find("\"approvalProof\":\"l1-"
                             "0123456789abcdef0123456789abcdef\""),
            std::string::npos);
  EXPECT_EQ(proved_json.find("\"approval_proof\""), std::string::npos);
  EXPECT_EQ(proved_json.find("\"lease\""), std::string::npos);
  EXPECT_EQ(proved_json.find("approval_token"), std::string::npos);
  EXPECT_NE(json.find("\"processNonce\":\"" + std::string(kProcess) + "\""),
            std::string::npos);
  EXPECT_NE(json.find("\"profileNonce\":\"" + std::string(kProfileNonce) + "\""),
            std::string::npos);
  EXPECT_NE(json.find("\"query\":\"view=goals\""), std::string::npos);
  EXPECT_EQ(json.find("referer"), std::string::npos);
  EXPECT_EQ(json.find("Referer"), std::string::npos);
  EXPECT_EQ(json.find("open the notes"), std::string::npos);
  EXPECT_FALSE(DocumentClaimMatches(*claim, "teach", "open the notes",
                                    claim->source, "req-1"));
  EXPECT_TRUE(DocumentClaimMatches(*claim, "do", "open the notes",
                                   claim->source, "req-1"));
  EXPECT_FALSE(MintDocumentClaim(Doc(), true, "ada", "studio", kProcess,
                                 kProfileNonce, "req-1", "wish",
                                 "open the notes"));
  StartupDocument child = Doc();
  child.primary_main_frame = false;
  EXPECT_FALSE(MintDocumentClaim(child, true, "ada", "studio", kProcess,
                                 kProfileNonce, "req-1", "do",
                                 "open the notes"));
  EXPECT_TRUE(MintDocumentClaim(Doc("/drops"), true, "ada", "studio", kProcess,
                                kProfileNonce, "req-1", "drop", "a note"));
  EXPECT_TRUE(MintDocumentClaim(Doc("/home/"), true, "ada", "studio", kProcess,
                                kProfileNonce, "req-1", "do", "a note"));
  StartupDocument blocked = Doc();
  blocked.query = "embed=1";
  EXPECT_FALSE(MintDocumentClaim(blocked, true, "ada", "studio", kProcess,
                                 kProfileNonce, "req-1", "do", "a note"));
  EXPECT_FALSE(MintDocumentClaim(Doc("/settings"), true, "ada", "studio",
                                 kProcess, kProfileNonce, "req-1", "do",
                                 "a note"));
  EXPECT_FALSE(session_->AllowsSaved(Doc("/drops"), true, "ada", "rev-1",
                                     Now()));
}

TEST_F(FeedFirstSessionTest, GrantPostStaysOnLoopbackAndWipesTheBody) {
  FakeSessionSource source;
  FakeGrantTransport transport;
  const GURL engine("http://127.0.0.1:3002");
  const std::array<uint8_t, 32> tag =
      crypto::hash::Sha256(std::string_view("sekret-token"));
  const std::optional<LoopbackResult> posted = FetchOfflineGrantBody(
      engine, "{\"browserEpoch\":0}", &source, &transport, true);
  ASSERT_TRUE(posted);
  ASSERT_TRUE(posted->status);
  ASSERT_TRUE(posted->bearer_tag);
  EXPECT_EQ(*posted->status, 200);
  EXPECT_EQ(posted->body, R"({"grant":null})");
  EXPECT_EQ(*posted->bearer_tag, tag);
  EXPECT_EQ(transport.sends, 1);
  EXPECT_EQ(transport.authorization, "Bearer sekret-token");
  EXPECT_EQ(transport.feed_first, "3");
  EXPECT_EQ(transport.body.find("sekret-token"), std::string::npos);
  EXPECT_EQ(transport.url,
            "http://127.0.0.1:3002/api/magician/v2/startup/snapshot");

  FakeGrantTransport again;
  EXPECT_FALSE(FetchOfflineGrantBody(GURL("https://evil.example/"),
                                     "{\"browserEpoch\":0}", &source, &again,
                                     true));
  EXPECT_EQ(again.sends, 0);
  EXPECT_FALSE(
      FetchOfflineGrantBody(engine, "sekret-token", &source, &again, true));
  EXPECT_EQ(again.sends, 0);

  again.fail_send = true;
  const std::optional<LoopbackResult> down = FetchOfflineGrantBody(
      engine, "{\"browserEpoch\":0}", &source, &again, true);
  ASSERT_TRUE(down);
  EXPECT_FALSE(down->status);
  EXPECT_TRUE(down->body.empty());
  ASSERT_TRUE(down->bearer_tag);
  EXPECT_EQ(*down->bearer_tag, tag);
  EXPECT_EQ(again.sends, 1);
  EXPECT_EQ(again.feed_first, "3");

  FakeGrantTransport denied;
  denied.status_code = 401;
  denied.response = "nope";
  const std::optional<LoopbackResult> http = FetchOfflineGrantBody(
      engine, "{\"browserEpoch\":0}", &source, &denied, true);
  ASSERT_TRUE(http);
  ASSERT_TRUE(http->status);
  EXPECT_EQ(*http->status, 401);
  EXPECT_EQ(http->body, "nope");
  ASSERT_TRUE(http->bearer_tag);
  EXPECT_EQ(*http->bearer_tag, tag);
  EXPECT_EQ(denied.feed_first, "3");

  FakeGrantTransport closed;
  const std::optional<LoopbackResult> quiet = FetchOfflineGrantBody(
      engine, "{\"browserEpoch\":0}", &source, &closed, false);
  ASSERT_TRUE(quiet);
  EXPECT_EQ(closed.sends, 1);
  EXPECT_EQ(closed.authorization, "Bearer sekret-token");
  EXPECT_TRUE(closed.feed_first.empty());

  FakeGrantTransport document;
  const std::optional<DocumentClaim> claim = MintDocumentClaim(
      Doc(), true, "ada", "studio", "process-nonce-0001",
      "profile-nonce-0001", "req-1", "drop", "a note");
  ASSERT_TRUE(claim);
  const std::optional<int> status = PostDocumentClaim(
      engine, DocumentClaimJson(*claim), &source, &document, true);
  ASSERT_TRUE(status);
  EXPECT_EQ(*status, 200);
  EXPECT_EQ(document.feed_first, "3");
  EXPECT_NE(document.url.find("/api/magician/v2/startup/document"),
            std::string::npos);
  EXPECT_EQ(document.url.find("/startup/accept"), std::string::npos);

  FakeGrantTransport closed_document;
  const std::optional<int> quiet_claim = PostDocumentClaim(
      engine, DocumentClaimJson(*claim), &source, &closed_document, false);
  ASSERT_TRUE(quiet_claim);
  EXPECT_TRUE(closed_document.feed_first.empty());
}

TEST_F(FeedFirstSessionTest, PlatformKeyDoesNotUseAFileFallback) {
  MapKeyStore store;
  store.fail_read = true;
  EXPECT_FALSE(LoadOrCreatePlatformKey(&store).ok);
  store.fail_read = false;
  store.write_ok = false;
  EXPECT_FALSE(LoadOrCreatePlatformKey(&store).ok);
  store.write_ok = true;
  const PlatformKeyMaterial created = LoadOrCreatePlatformKey(&store);
  EXPECT_TRUE(created.ok);
  EXPECT_EQ(created.key.size(), 32u);
  EXPECT_EQ(created.key_id.size(), 64u);
  const PlatformKeyMaterial again = LoadOrCreatePlatformKey(&store);
  EXPECT_EQ(again.key_id, created.key_id);
  EXPECT_EQ(again.key, created.key);

  SealingCipher sealing;
  sealing.Install(created.kind, created.key_id, created.key);
  MemoryStartupStore memory;
  StartupSession session(&memory, &sealing, "install-1", Nonce(8));
  session.Touch(kProfile, "sealed");
  const GrantEnvelope grant =
      WireGrant(&session, ProjectionJson(kTitle), Hex64('e'), "gen-a",
                "install-1");
  // WireGrant reads the test fixture session unless we pass this session.
  GrantEnvelope sealed = grant;
  sealed.process_nonce = session.process_nonce();
  sealed.profile_nonce = session.profile_nonce_for_testing(kProfile);
  sealed.epoch = session.epoch_for_testing(kProfile);
  sealed.key_id = created.key_id;
  EXPECT_EQ(session.ConsumeAuthenticatedGrant(
                kProfile, sealed,
                session.publish_generation_for_testing(kProfile), Now()),
            StartupSession::GrantConsumeResult::kPublished);
  const StartupRecord* row = memory.Find("sealed");
  ASSERT_NE(row, nullptr);
  EXPECT_EQ(row->ciphertext.find(kTitle), std::string::npos);
  EXPECT_EQ(sealing.Decrypt(row->ciphertext), std::nullopt);
}

bool PublishGrant(StartupSession* session,
                  const char* generation = "gen-a",
                  char engine_key = 'a',
                  const char* install = "install-1") {
  session->NoteBearer(kProfile, std::string("sekret-token"));
  const GrantEnvelope grant =
      WireGrant(session, ProjectionJson(kTitle), Hex64(engine_key),
                generation, install);
  return session->ConsumeAuthenticatedGrant(
             kProfile, grant,
             session->publish_generation_for_testing(kProfile), Now()) ==
         StartupSession::GrantConsumeResult::kPublished;
}

std::array<uint8_t, 32> Tag(std::string_view token) {
  return crypto::hash::Sha256(token);
}

std::string GrantBodyFor(StartupSession* session,
                         std::string json,
                         const char* generation = "gen-a",
                         char engine_key = 'a',
                         const char* install = "install-1") {
  return CamelHttp(WireGrant(session, std::move(json), Hex64(engine_key),
                             generation, install));
}

struct RetireCapture {
  std::string process;
  std::string profile_nonce;
  uint64_t epoch = 0;
  int attempts = 0;
};

RetireCapture CaptureRetire(StartupSession* session) {
  RetireCapture captured;
  captured.process = session->process_nonce();
  captured.profile_nonce = session->profile_nonce_for_testing(kProfile);
  captured.epoch = session->epoch_for_testing(kProfile);
  captured.attempts = session->exchange_attempts_for_testing(kProfile);
  return captured;
}

uint64_t ExpectRetirePost(StartupSession* session,
                          const RetireCapture& before) {
  EXPECT_TRUE(session->pending_retire_for_testing(kProfile));
  EXPECT_FALSE(session->retire_in_flight_for_testing(kProfile));
  EXPECT_EQ(session->exchange_attempts_for_testing(kProfile),
            before.attempts);
  StartupSession::RetirePost post = session->BeginRetirePost(kProfile);
  EXPECT_TRUE(post.started);
  EXPECT_NE(post.body.find("\"retireAuthority\":true"), std::string::npos);
  EXPECT_EQ(post.body.find("retiredNavigationId"), std::string::npos);
  EXPECT_NE(post.body.find(before.process), std::string::npos);
  EXPECT_NE(post.body.find(before.profile_nonce), std::string::npos);
  const std::string epoch_field =
      "\"browserEpoch\":" + base::NumberToString(before.epoch + 1);
  EXPECT_NE(post.body.find(epoch_field), std::string::npos);
  return post.retire_post_id;
}

struct SeenRow {
  std::string id;
  std::string stage;
  std::string kind;
};

std::vector<SeenRow> SeenRows(StartupSession* session,
                              const StartupDocument& document) {
  std::vector<SeenRow> rows;
  const std::optional<base::Value> value = base::JSONReader::Read(
      session->ReadStartupQueue(document, true), base::JSON_PARSE_RFC);
  if (!value || !value->is_list()) {
    return rows;
  }
  for (const base::Value& item : value->GetList()) {
    if (!item.is_dict()) {
      continue;
    }
    const base::DictValue& dict = item.GetDict();
    SeenRow row;
    if (const std::string* id = dict.FindString("id")) {
      row.id = *id;
    }
    if (const std::string* stage = dict.FindString("stage")) {
      row.stage = *stage;
    }
    if (const std::string* kind = dict.FindString("kind")) {
      row.kind = *kind;
    }
    rows.push_back(std::move(row));
  }
  return rows;
}

std::string StageOf(const std::vector<SeenRow>& rows, std::string_view id) {
  for (const SeenRow& row : rows) {
    if (row.id == id) {
      return row.stage;
    }
  }
  return std::string();
}

QueueClaimDecision ClaimRow(StartupSession* session,
                            const StartupDocument& document,
                            std::string_view id,
                            std::string_view stage,
                            std::string_view handle,
                            int64_t navigation_at_send) {
  return session->BeginQueueClaim(document, true, id, stage, handle, "ada",
                                  "studio", navigation_at_send);
}

TEST(WorkspaceSignInPathTest, RequiresAnExactUniqueDirectoryComponent) {
  const base::FilePath root(FILE_PATH_LITERAL("profiles"));
  auto mappings = base::DictValue()
                      .Set("owner/personal", "Default")
                      .Set("owner/work", "Profile 1");
  EXPECT_EQ(MappedSignInProfile(mappings, "owner/personal", root),
            root.AppendASCII("Default"));
  EXPECT_EQ(MappedSignInProfile(mappings, "owner/work", root),
            root.AppendASCII("Profile 1"));
  EXPECT_FALSE(MappedSignInProfile(mappings, "foreign/work", root));

  mappings.Set("foreign/work", "Profile 1");
  EXPECT_FALSE(MappedSignInProfile(mappings, "owner/work", root));
  mappings.Set("owner/work", "../Profile 2");
  EXPECT_FALSE(MappedSignInProfile(mappings, "owner/work", root));
  mappings.Set("owner/work", ".");
  EXPECT_FALSE(MappedSignInProfile(mappings, "owner/work", root));
}

TEST_F(FeedFirstSessionTest, WorkspaceParentRequiresTheExpectedScope) {
  const auto now = base::Time::Now();
  auto wire = WireGrant(session_.get(), ProjectionJson(kTitle), Hex64('a'),
                        "gen-a", "install-1");
  wire.expiry = now + base::Hours(1);
  wire.scope = Scope{"ada", "default"};
  const auto required = wire.scope;

  ASSERT_TRUE(session_->TryStartWorkspaceParentExchange(kProfile));
  const auto first = session_->attempt_id_for_testing(kProfile);
  const auto generation = session_->publish_generation_for_testing(kProfile);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, first, generation, 200, CamelHttp(wire),
                Tag("parent-token"), now, Scope{"other", "default"}),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_FALSE(session_->VerifiedScope(kProfile));
  EXPECT_FALSE(session_->VerifiedSessionBearerTag(kProfile));

  // The failed candidate did not publish or hold the profile's shared slot.
  ASSERT_TRUE(session_->TryStartWorkspaceParentExchange(kProfile));
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, session_->attempt_id_for_testing(kProfile),
                generation, 200, CamelHttp(wire), Tag("parent-token"), now,
                required),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_EQ(session_->VerifiedScope(kProfile), required);
  EXPECT_TRUE(session_->MatchesSessionBearerTag(kProfile, Tag("parent-token")));
}

TEST_F(FeedFirstSessionTest, SettledRetirementStillFencesWorkspaceParent) {
  ASSERT_TRUE(session_->SignOut(Doc(), true));
  const auto retire = session_->BeginRetirePost(kProfile);
  ASSERT_TRUE(retire.started);
  session_->CompleteRetireFetch(kProfile, retire.retire_post_id, 200);
  EXPECT_FALSE(session_->pending_retire_for_testing(kProfile));
  EXPECT_FALSE(session_->TryStartWorkspaceParentExchange(kProfile));
  EXPECT_TRUE(session_->TryStartExchange(kProfile));
}

TEST_F(FeedFirstSessionTest, BearerTagFollowsTheAttemptThatSentIt) {
  // This retire is about the tag, not the authority post.
  session_->SetOfflineGrantsForTesting(false);
  EXPECT_FALSE(session_->RetireCredential(Doc(), true, "sekret-token"));
  session_->NoteBearer(kProfile, std::string("sekret-token"));
  EXPECT_FALSE(session_->RetireCredential(Doc(), true, "other-token"));
  EXPECT_TRUE(session_->RetireCredential(Doc(), true, "sekret-token"));

  session_->SetOfflineGrantsForTesting(true);
  ASSERT_TRUE(session_->TryStartExchange(kProfile));
  const uint64_t first = session_->attempt_id_for_testing(kProfile);
  session_->FinishExchange(kProfile);
  ASSERT_TRUE(session_->TryStartExchange(kProfile));
  const uint64_t second = session_->attempt_id_for_testing(kProfile);
  EXPECT_NE(first, second);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, second,
                session_->publish_generation_for_testing(kProfile), 200,
                GrantBodyFor(session_.get(), ProjectionJson(kTitle)),
                Tag("second-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_EQ(SavedTitle(Context()), kTitle);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, first,
                session_->publish_generation_for_testing(kProfile), 200,
                GrantBodyFor(session_.get(), ProjectionJson("OTHER_TITLE")),
                Tag("first-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_EQ(SavedTitle(Context()), kTitle);
  EXPECT_EQ(Context().find("OTHER_TITLE"), std::string::npos);
  EXPECT_FALSE(session_->RetireCredential(Doc(), true, "first-token"));
  EXPECT_TRUE(session_->RetireCredential(Doc(), true, "second-token"));
  const StartupSession::RetirePost retire = session_->BeginRetirePost(kProfile);
  ASSERT_TRUE(retire.started);
  session_->CompleteRetireFetch(kProfile, retire.retire_post_id, 200);
  EXPECT_FALSE(session_->pending_retire_for_testing(kProfile));

  session_->NoteBearer(kProfile, std::string("kept-token"));
  ASSERT_TRUE(session_->TryStartExchange(kProfile));
  const uint64_t failed = session_->attempt_id_for_testing(kProfile);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, failed,
                session_->publish_generation_for_testing(kProfile),
                std::nullopt, std::string(), Tag("other-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_FALSE(session_->RetireCredential(Doc(), true, "other-token"));
  EXPECT_TRUE(session_->RetireCredential(Doc(), true, "kept-token"));
}

TEST_F(FeedFirstSessionTest, MismatchedTagRetiresAndDropsTheBody) {
  session_->SetOfflineGrantsForTesting(true);
  ASSERT_TRUE(PublishGrant(session_.get()));
  const StartupSession::ExchangeTicket ticket =
      session_->BeginRevalidate(kProfile, 11);
  ASSERT_TRUE(ticket.started);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, ticket.attempt_id,
                ticket.observed_publish_generation, 200,
                GrantBodyFor(session_.get(), ProjectionJson("OTHER_TITLE")),
                Tag("other-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_EQ(SavedTitle(Context()), "");
  EXPECT_EQ(Context().find("OTHER_TITLE"), std::string::npos);
  EXPECT_FALSE(session_->pending_retire_for_testing(kProfile));
  EXPECT_FALSE(session_->RetireCredential(Doc(), true, "sekret-token"));
  EXPECT_FALSE(session_->RetireCredential(Doc(), true, "other-token"));
}

TEST_F(FeedFirstSessionTest, RevalidateProbeFollowsStatusAndNavigation) {
  session_->SetOfflineGrantsForTesting(true);
  ASSERT_TRUE(session_->TryStartExchange(kProfile));
  session_->FinishExchange(kProfile);
  ASSERT_TRUE(session_->TryStartExchange(kProfile));
  session_->FinishExchange(kProfile);
  EXPECT_EQ(session_->exchange_attempts_for_testing(kProfile), 2);
  EXPECT_FALSE(session_->TryStartExchange(kProfile));
  ASSERT_TRUE(PublishGrant(session_.get()));
  EXPECT_EQ(session_->exchange_attempts_for_testing(kProfile), 0);
  EXPECT_TRUE(session_->probe_armed_for_testing(kProfile));
  session_->NoteRetiredNavigation(kProfile, 11);

  StartupSession::ExchangeTicket ticket =
      session_->BeginRevalidate(kProfile, 11);
  ASSERT_TRUE(ticket.started);
  EXPECT_EQ(session_->exchange_attempts_for_testing(kProfile), 0);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, ticket.attempt_id,
                ticket.observed_publish_generation, 200,
                GrantBodyFor(session_.get(), ProjectionJson(kTitle)),
                Tag("sekret-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_FALSE(session_->probe_armed_for_testing(kProfile));
  EXPECT_EQ(SavedTitle(Context()), kTitle);
  EXPECT_FALSE(session_->retired_navigation_for_testing(kProfile));
  EXPECT_FALSE(session_->TryStartExchange(kProfile));
  EXPECT_FALSE(session_->BeginRevalidate(kProfile, 11).started);

  EXPECT_FALSE(session_->probe_armed_for_testing(kProfile));
  session_->OnFeedAttach(kProfile, 11);
  EXPECT_FALSE(session_->probe_armed_for_testing(kProfile));
  session_->OnFeedAttach(kProfile, 22);
  EXPECT_TRUE(session_->probe_armed_for_testing(kProfile));

  session_->NoteRetiredNavigation(kProfile, 11);
  ticket = session_->BeginRevalidate(kProfile, 22);
  ASSERT_TRUE(ticket.started);
  EXPECT_EQ(session_->exchange_attempts_for_testing(kProfile), 0);
  EXPECT_NE(ticket.body.find("\"retiredNavigationId\":11"),
            std::string::npos);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, ticket.attempt_id,
                ticket.observed_publish_generation, std::nullopt,
                std::string(), Tag("sekret-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_TRUE(session_->probe_armed_for_testing(kProfile));
  EXPECT_EQ(SavedTitle(Context()), kTitle);
  EXPECT_EQ(session_->retired_navigation_for_testing(kProfile), 11);

  ticket = session_->BeginRevalidate(kProfile, 22);
  ASSERT_TRUE(ticket.started);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, ticket.attempt_id,
                ticket.observed_publish_generation, 503, std::string(),
                Tag("sekret-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_TRUE(session_->probe_armed_for_testing(kProfile));
  EXPECT_EQ(SavedTitle(Context()), kTitle);
  EXPECT_EQ(session_->retired_navigation_for_testing(kProfile), 11);

  session_->NoteRetiredNavigation(kProfile, 11);
  ticket = session_->BeginRevalidate(kProfile, 22);
  ASSERT_TRUE(ticket.started);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, ticket.attempt_id,
                ticket.observed_publish_generation, 403, std::string(),
                Tag("sekret-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_TRUE(session_->probe_armed_for_testing(kProfile));
  EXPECT_EQ(SavedTitle(Context()), kTitle);
  EXPECT_EQ(session_->retired_navigation_for_testing(kProfile), 11);

  ticket = session_->BeginRevalidate(kProfile, 22);
  ASSERT_TRUE(ticket.started);
  GrantEnvelope boot =
      WireGrant(session_.get(), ProjectionJson(kTitle), Hex64('a'), "gen-a",
                "install-1");
  boot.boot_id = "boot-9";
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, ticket.attempt_id,
                ticket.observed_publish_generation, 200, CamelHttp(boot),
                Tag("sekret-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_EQ(SavedTitle(Context()), kTitle);
  EXPECT_FALSE(session_->probe_armed_for_testing(kProfile));
  EXPECT_FALSE(session_->retired_navigation_for_testing(kProfile));

  session_->OnFeedAttach(kProfile, 23);
  ticket = session_->BeginRevalidate(kProfile, 23);
  ASSERT_TRUE(ticket.started);
  GrantEnvelope mismatch =
      WireGrant(session_.get(), ProjectionJson(kTitle), Hex64('a'), "gen-a",
                "install-1");
  mismatch.profile_nonce = std::string(32, 'b');
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, ticket.attempt_id,
                ticket.observed_publish_generation, 200,
                CamelHttp(mismatch), Tag("sekret-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_EQ(SavedTitle(Context()), kTitle);
  EXPECT_FALSE(session_->probe_armed_for_testing(kProfile));

  session_->OnFeedAttach(kProfile, 24);
  ticket = session_->BeginRevalidate(kProfile, 24);
  ASSERT_TRUE(ticket.started);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, ticket.attempt_id,
                ticket.observed_publish_generation, 200,
                R"({"grant":null})", Tag("sekret-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_EQ(SavedTitle(Context()), kTitle);
  EXPECT_FALSE(session_->probe_armed_for_testing(kProfile));

  session_->OnFeedAttach(kProfile, 25);
  ticket = session_->BeginRevalidate(kProfile, 25);
  ASSERT_TRUE(ticket.started);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, ticket.attempt_id,
                ticket.observed_publish_generation, 200, R"({"grant":1})",
                Tag("sekret-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_EQ(SavedTitle(Context()), kTitle);
  EXPECT_FALSE(session_->probe_armed_for_testing(kProfile));
  EXPECT_EQ(session_->exchange_attempts_for_testing(kProfile), 0);
}

TEST_F(FeedFirstSessionTest, RetiredIdentityStartsOneColdExchange) {
  session_->SetOfflineGrantsForTesting(true);
  ASSERT_TRUE(PublishGrant(session_.get()));
  StartupSession::ExchangeTicket ticket =
      session_->BeginRevalidate(kProfile, 11);
  ASSERT_TRUE(ticket.started);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, ticket.attempt_id,
                ticket.observed_publish_generation, 200,
                GrantBodyFor(session_.get(), ProjectionJson(kTitle), "gen-b"),
                Tag("sekret-token"), Now()),
            StartupSession::GrantFetchEffect::kStartCold);
  EXPECT_EQ(SavedTitle(Context()), "");
  EXPECT_FALSE(session_->pending_retire_for_testing(kProfile));
  EXPECT_TRUE(session_->TryStartExchange(kProfile));
  EXPECT_FALSE(session_->TryStartExchange(kProfile));
  session_->FinishExchange(kProfile);

  ASSERT_TRUE(PublishGrant(session_.get()));
  ticket = session_->BeginRevalidate(kProfile, 12);
  ASSERT_TRUE(ticket.started);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, ticket.attempt_id,
                ticket.observed_publish_generation, 200,
                GrantBodyFor(session_.get(), ProjectionJson(kTitle), "gen-a",
                             'b'),
                Tag("sekret-token"), Now()),
            StartupSession::GrantFetchEffect::kStartCold);
  EXPECT_EQ(SavedTitle(Context()), "");
  EXPECT_TRUE(session_->TryStartExchange(kProfile));
  EXPECT_FALSE(session_->TryStartExchange(kProfile));
  session_->FinishExchange(kProfile);

  ASSERT_TRUE(PublishGrant(session_.get()));
  ticket = session_->BeginRevalidate(kProfile, 13);
  ASSERT_TRUE(ticket.started);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, ticket.attempt_id,
                ticket.observed_publish_generation, 200,
                GrantBodyFor(session_.get(), ProjectionJson(kTitle), "gen-a",
                             'a', "install-2"),
                Tag("sekret-token"), Now()),
            StartupSession::GrantFetchEffect::kStartCold);
  EXPECT_EQ(SavedTitle(Context()), "");
  EXPECT_EQ(session_->installation_id_for_testing(), "install-2");
  EXPECT_FALSE(session_->pending_retire_for_testing(kProfile));
  EXPECT_TRUE(session_->TryStartExchange(kProfile));
  EXPECT_FALSE(session_->TryStartExchange(kProfile));
}

TEST_F(FeedFirstSessionTest, Http401RetiresOnlyTheConfirmedCurrentGrant) {
  session_->SetOfflineGrantsForTesting(true);
  ASSERT_TRUE(session_->TryStartExchange(kProfile));
  const uint64_t cold = session_->attempt_id_for_testing(kProfile);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, cold,
                session_->publish_generation_for_testing(kProfile), 401,
                std::string(), Tag("sekret-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_EQ(session_->exchange_attempts_for_testing(kProfile), 1);
  EXPECT_EQ(SavedTitle(Context()), "");

  ASSERT_TRUE(PublishGrant(session_.get()));
  const StartupSession::ExchangeTicket ticket =
      session_->BeginRevalidate(kProfile, 11);
  ASSERT_TRUE(ticket.started);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, ticket.attempt_id - 1,
                ticket.observed_publish_generation, 401, std::string(),
                Tag("sekret-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_EQ(SavedTitle(Context()), kTitle);
  EXPECT_FALSE(session_->BeginRevalidate(kProfile, 11).started);

  session_->NoteRetiredNavigation(kProfile, 11);
  EXPECT_EQ(session_->CompleteGrantFetch(
                kProfile, ticket.attempt_id,
                ticket.observed_publish_generation, 401, std::string(),
                Tag("sekret-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  EXPECT_EQ(SavedTitle(Context()), "");
  EXPECT_FALSE(session_->pending_retire_for_testing(kProfile));
  EXPECT_EQ(session_->exchange_attempts_for_testing(kProfile), 0);
  EXPECT_EQ(session_->retired_navigation_for_testing(kProfile), 11);
  const StartupSession::OfflineGrantAttempt again =
      session_->PrepareOfflineGrantAttempt(kProfile);
  EXPECT_TRUE(again.ready);
  EXPECT_NE(again.body.find("\"retiredNavigationId\":11"), std::string::npos);
  session_->NoteBearer(kProfile, std::string("sekret-token"));
  EXPECT_TRUE(session_->TryStartExchange(kProfile));
}

TEST_F(FeedFirstSessionTest, ScheduledRetirePostsTheCapturedNonce) {
  ASSERT_TRUE(PublishGrant(session_.get()));
  EXPECT_TRUE(session_->SignOut(Doc(), true));
  EXPECT_TRUE(session_->pending_retire_for_testing(kProfile));
  StartupSession::RetirePost opened = session_->BeginRetirePost(kProfile);
  ASSERT_TRUE(opened.started);
  session_->CompleteRetireFetch(kProfile, opened.retire_post_id, 200);
  EXPECT_FALSE(session_->pending_retire_for_testing(kProfile));
  EXPECT_EQ(SavedTitle(Context()), "");

  session_->SetOfflineGrantsForTesting(false);
  ASSERT_TRUE(PublishGrant(session_.get()));
  EXPECT_TRUE(session_->SignOut(Doc(), true));
  EXPECT_FALSE(session_->pending_retire_for_testing(kProfile));
  EXPECT_EQ(SavedTitle(Context()), "");

  session_->SetOfflineGrantsForTesting(true);
  ASSERT_TRUE(PublishGrant(session_.get()));
  RetireCapture before = CaptureRetire(session_.get());
  EXPECT_TRUE(session_->SignOut(Doc(), true));
  EXPECT_EQ(SavedTitle(Context()), "");
  uint64_t post = ExpectRetirePost(session_.get(), before);
  session_->CompleteRetireFetch(kProfile, post, 200);
  EXPECT_FALSE(session_->pending_retire_for_testing(kProfile));

  ASSERT_TRUE(PublishGrant(session_.get()));
  before = CaptureRetire(session_.get());
  EXPECT_TRUE(
      session_->RetireCredential(Doc(), true, "sekret-token"));
  EXPECT_EQ(SavedTitle(Context()), "");
  post = ExpectRetirePost(session_.get(), before);
  session_->CompleteRetireFetch(kProfile, post, 200);

  ASSERT_TRUE(PublishGrant(session_.get()));
  before = CaptureRetire(session_.get());
  EXPECT_TRUE(session_->ConfirmRevocation(kProfile));
  EXPECT_EQ(SavedTitle(Context()), "");
  post = ExpectRetirePost(session_.get(), before);
  session_->CompleteRetireFetch(kProfile, post, 200);

  ASSERT_TRUE(PublishGrant(session_.get()));
  before = CaptureRetire(session_.get());
  EXPECT_TRUE(session_->ReplaceServer(kProfile));
  EXPECT_EQ(SavedTitle(Context()), "");
  post = ExpectRetirePost(session_.get(), before);
  session_->CompleteRetireFetch(kProfile, post, 200);

  ASSERT_TRUE(PublishGrant(session_.get()));
  before = CaptureRetire(session_.get());
  EXPECT_TRUE(session_->ChangeScope(kProfile, Scope{"ada", "other"}));
  EXPECT_EQ(SavedTitle(Context()), "");
  post = ExpectRetirePost(session_.get(), before);
  session_->CompleteRetireFetch(kProfile, post, 200);
  EXPECT_FALSE(session_->pending_retire_for_testing(kProfile));
}

TEST_F(FeedFirstSessionTest, RetireCompletionStopsWithoutPublishing) {
  session_->SetOfflineGrantsForTesting(true);
  EXPECT_FALSE(session_->probe_armed_for_testing(kProfile));
  EXPECT_TRUE(session_->ConfirmRevocation(kProfile));
  StartupSession::RetirePost post = session_->BeginRetirePost(kProfile);
  ASSERT_TRUE(post.started);
  session_->CompleteRetireFetch(kProfile, post.retire_post_id, 200);
  EXPECT_FALSE(session_->pending_retire_for_testing(kProfile));
  EXPECT_FALSE(session_->probe_armed_for_testing(kProfile));
  EXPECT_EQ(SavedTitle(Context()), "");
  EXPECT_EQ(session_->exchange_attempts_for_testing(kProfile), 0);

  EXPECT_TRUE(session_->ConfirmRevocation(kProfile));
  post = session_->BeginRetirePost(kProfile);
  session_->CompleteRetireFetch(kProfile, post.retire_post_id, 401);
  EXPECT_FALSE(session_->pending_retire_for_testing(kProfile));
  EXPECT_FALSE(session_->probe_armed_for_testing(kProfile));
  session_->NoteBearer(kProfile, std::string("sekret-token"));
  EXPECT_TRUE(session_->TryStartExchange(kProfile));
  session_->FinishExchange(kProfile);

  EXPECT_TRUE(session_->ConfirmRevocation(kProfile));
  post = session_->BeginRetirePost(kProfile);
  session_->CompleteRetireFetch(kProfile, post.retire_post_id, 400);
  EXPECT_FALSE(session_->pending_retire_for_testing(kProfile));

  EXPECT_TRUE(session_->ConfirmRevocation(kProfile));
  post = session_->BeginRetirePost(kProfile);
  session_->CompleteRetireFetch(kProfile, post.retire_post_id, 409);
  EXPECT_FALSE(session_->pending_retire_for_testing(kProfile));

  const int attempts = session_->exchange_attempts_for_testing(kProfile);
  EXPECT_TRUE(session_->ConfirmRevocation(kProfile));
  post = session_->BeginRetirePost(kProfile);
  const StartupSession::FeedAttachPlan busy =
      session_->OnFeedAttach(kProfile, 11);
  EXPECT_FALSE(busy.retire);
  EXPECT_FALSE(busy.cold);
  EXPECT_FALSE(busy.revalidate);
  session_->CompleteRetireFetch(kProfile, post.retire_post_id, std::nullopt);
  EXPECT_TRUE(session_->pending_retire_for_testing(kProfile));
  EXPECT_FALSE(session_->retire_in_flight_for_testing(kProfile));
  EXPECT_EQ(session_->exchange_attempts_for_testing(kProfile), attempts);
  const StartupSession::FeedAttachPlan again =
      session_->OnFeedAttach(kProfile, 11);
  EXPECT_TRUE(again.retire);
  EXPECT_FALSE(again.cold);
  EXPECT_FALSE(again.revalidate);

  post = session_->BeginRetirePost(kProfile);
  ASSERT_TRUE(post.started);
  session_->CompleteRetireFetch(kProfile, post.retire_post_id, 503);
  EXPECT_TRUE(session_->pending_retire_for_testing(kProfile));
  EXPECT_FALSE(session_->retire_in_flight_for_testing(kProfile));
  const StartupSession::FeedAttachPlan retry =
      session_->OnFeedAttach(kProfile, 12);
  EXPECT_TRUE(retry.retire);
  EXPECT_FALSE(retry.cold);
  EXPECT_FALSE(retry.revalidate);
  EXPECT_EQ(session_->exchange_attempts_for_testing(kProfile), attempts);
  EXPECT_EQ(SavedTitle(Context()), "");
}

TEST_F(FeedFirstSessionTest, LateReplyAfterFailedSignOutDoesNotPublish) {
  MemoryStartupStore memory;
  FailNextWrite store(&memory);
  FakeCipher cipher;
  cipher.key = {KeyKind::kKeychain, "key-1"};
  StartupSession session(&store, &cipher, "install-1", Nonce(7));
  session.Touch(kProfile, "profile-a");
  session.SetOfflineGrantsForTesting(true);
  ASSERT_TRUE(PublishGrant(&session));
  const StartupSession::ExchangeTicket ticket =
      session.BeginRevalidate(kProfile, 11);
  ASSERT_TRUE(ticket.started);
  const uint64_t old_attempt = ticket.attempt_id;
  const uint64_t seen = ticket.observed_publish_generation;
  store.fail_next = true;
  EXPECT_FALSE(session.SignOut(Doc(), true));
  EXPECT_EQ(SavedTitle(session.ContextJson(Doc(), true, Now())), "");
  EXPECT_EQ(session.CompleteGrantFetch(
                kProfile, old_attempt, seen, 200,
                GrantBodyFor(&session, ProjectionJson("OTHER_TITLE")),
                Tag("sekret-token"), Now()),
            StartupSession::GrantFetchEffect::kNone);
  const std::string hidden = session.ContextJson(Doc(), true, Now());
  EXPECT_EQ(SavedTitle(hidden), "");
  EXPECT_EQ(hidden.find("OTHER_TITLE"), std::string::npos);
  EXPECT_EQ(hidden.find(kTitle), std::string::npos);

  StartupSession restarted(&memory, &cipher, "install-1", Nonce(8));
  restarted.Touch(kProfile, "profile-a");
  const std::string json = restarted.ContextJson(Doc(), true, Now());
  EXPECT_EQ(SavedTitle(json), "");
  EXPECT_EQ(json.find(kTitle), std::string::npos);
  EXPECT_EQ(json.find("OTHER_TITLE"), std::string::npos);
  EXPECT_EQ(cipher.decrypts, 0);
}

TEST_F(FeedFirstSessionTest, SavedConnectionClaimsNeverReturnAsCheckingWork) {
  session_->SetOfflineGrantsForTesting(true);
  session_->NoteBearer(kProfile, std::string("sekret-token"));
  ASSERT_TRUE(PublishGrant(session_.get()));
  const Scope scope{"ada", "studio"};
  const std::string handle = Handle();
  const StartupDocument home = Doc();
  EXPECT_FALSE(session_->EnqueueStartupRequest(
      home, false, "connect", "fd3-resume:whatsapp:old-drop", handle,
      std::nullopt));
  ASSERT_TRUE(session_->EnqueueStartupRequest(
      home, false, "connect", "fd3-resume:whatsapp:old-drop", handle, scope));
  const auto rows = SeenRows(session_.get(), home);
  ASSERT_EQ(rows.size(), 1u);
  const auto sent = ClaimRow(session_.get(), home, rows[0].id, "queued", handle,
                             home.navigation_id);
  ASSERT_EQ(sent.send, QueueClaimSend::kPost);
  const auto wire = base::JSONReader::ReadDict(sent.wire_json,
                                               base::JSON_PARSE_RFC);
  ASSERT_TRUE(wire);
  const std::string* operation = wire->FindString("operation");
  ASSERT_TRUE(operation);
  EXPECT_EQ(*operation, "connect");
  session_->DemoteSendingQueueClaims(kProfile, home.navigation_id);
  const auto retired = SeenRows(session_.get(), home);
  ASSERT_EQ(retired.size(), 1u);
  EXPECT_EQ(retired[0].stage, "canceled");
}

TEST_F(FeedFirstSessionTest, DevClaimPinsProjectAndOriginalSource) {
  session_->SetOfflineGrantsForTesting(true);
  session_->NoteBearer(kProfile, std::string("sekret-token"));
  auto grant = Envelope();
  const base::Time now = base::Time::Now();
  grant.expiry = now + base::Hours(2);
  ASSERT_EQ(session_->ConsumeAuthenticatedGrant(
                kProfile, grant,
                session_->publish_generation_for_testing(kProfile), now),
            StartupSession::GrantConsumeResult::kPublished);
  const Scope scope{"ada", "studio"};
  const std::string handle = Handle();
  const StartupDocument home = Doc();
  EXPECT_FALSE(session_->EnqueueStartupRequest(
      home, false, "dev", "Build the status card", handle, scope));
  EXPECT_FALSE(session_->EnqueueStartupRequest(home, false, "dev",
                                               "Build the status card", handle,
                                               std::nullopt, "project-1"));
  ASSERT_TRUE(session_->EnqueueStartupRequest(
      home, false, "dev", "Build the status card", handle, scope, "project-1"));

  const auto rows = SeenRows(session_.get(), home);
  ASSERT_EQ(rows.size(), 1u);
  const auto sent = ClaimRow(session_.get(), home, rows[0].id, "queued", handle,
                             home.navigation_id);
  ASSERT_EQ(sent.send, QueueClaimSend::kDirectDev);
  EXPECT_TRUE(sent.wire_json.empty());
  EXPECT_NE(sent.page_json.find("project-1"), std::string::npos);
  EXPECT_NE(sent.page_json.find("Build the status card"), std::string::npos);
  EXPECT_FALSE(session_->CancelStartupRequest(home, false, rows[0].id, handle));
  session_->DemoteSendingQueueClaims(kProfile, home.navigation_id);

  auto restored = home;
  restored.navigation_id += 1;
  ASSERT_EQ(SeenRows(session_.get(), restored).size(), 1u);
  EXPECT_FALSE(
      session_->CancelStartupRequest(restored, false, rows[0].id, handle));
  const auto checking = ClaimRow(session_.get(), restored, rows[0].id,
                                 "checking", handle, restored.navigation_id);
  ASSERT_EQ(checking.send, QueueClaimSend::kDirectDev);
  EXPECT_NE(checking.page_json.find("project-1"), std::string::npos);
  EXPECT_EQ(checking.page_json.find("Build the status card"),
            std::string::npos);
  const auto json =
      base::JSONReader::ReadDict(checking.page_json, base::JSON_PARSE_RFC);
  ASSERT_TRUE(json);
  const auto* lease = json->FindString("lease");
  ASSERT_TRUE(lease);
  session_->FinishStartupRequest(kProfile, *lease, "queued", "");
  const auto needs_source = SeenRows(session_.get(), restored);
  ASSERT_EQ(needs_source.size(), 1u);
  EXPECT_EQ(needs_source[0].stage, "needs-source");
  EXPECT_TRUE(
      session_->CancelStartupRequest(restored, false, rows[0].id, handle));
  EXPECT_TRUE(SeenRows(session_.get(), restored).empty());
  EXPECT_EQ(ClaimRow(session_.get(), restored, rows[0].id, "queued", handle,
                     restored.navigation_id)
                .send,
            QueueClaimSend::kNone);
}

TEST_F(FeedFirstSessionTest, FloorDevCanWaitForAnExactScopedFeed) {
  const auto floor = Doc("/composer");
  const Scope scope{"ada", "studio"};
  EXPECT_FALSE(session_->EnqueueStartupFloorDev(floor, scope, "project-1",
                                                "Build the status card"));

  session_->SetOfflineGrantsForTesting(true);
  session_->NoteBearer(kProfile, std::string("sekret-token"));
  auto grant = Envelope();
  const base::Time now = base::Time::Now();
  grant.expiry = now + base::Hours(2);
  ASSERT_EQ(session_->ConsumeAuthenticatedGrant(
                kProfile, grant,
                session_->publish_generation_for_testing(kProfile), now),
            StartupSession::GrantConsumeResult::kPublished);
  EXPECT_FALSE(session_->EnqueueStartupFloorDev(
      floor, Scope{"ada", "other"}, "project-1", "Build the status card"));
  EXPECT_FALSE(session_->EnqueueStartupFloorDev(floor, scope, "../project",
                                                "Build the status card"));
  ASSERT_TRUE(session_->EnqueueStartupFloorDev(floor, scope, "project-1",
                                               "Build the status card"));
  ASSERT_TRUE(session_->EnqueueStartupFloorDev(floor, scope, "project-2",
                                               "Build the summary card"));
  EXPECT_TRUE(SeenRows(session_.get(), floor).empty());
  const std::string local = session_->ReadStartupFloorDevQueue(kProfile, scope);
  EXPECT_NE(local.find("queued"), std::string::npos);
  EXPECT_EQ(local.find("Build the status card"), std::string::npos);
  EXPECT_EQ(local.find("project-1"), std::string::npos);
  EXPECT_EQ(session_->ReadStartupFloorDevQueue(kProfile, Scope{"ada", "other"}),
            "[]");

  auto feed = Doc();
  ++feed.navigation_id;
  const auto rows = SeenRows(session_.get(), feed);
  ASSERT_EQ(rows.size(), 2u);
  const auto handle = Handle();
  EXPECT_EQ(session_
                ->BeginQueueClaim(feed, false, rows[0].id, "queued", handle,
                                  "ada", "other", feed.navigation_id)
                .send,
            QueueClaimSend::kNone);
  const auto claimed = ClaimRow(session_.get(), feed, rows[0].id, "queued",
                                handle, feed.navigation_id);
  ASSERT_EQ(claimed.send, QueueClaimSend::kDirectDev);
  EXPECT_NE(claimed.page_json.find("project-1"), std::string::npos);
  EXPECT_NE(claimed.page_json.find("Build the status card"), std::string::npos);

  session_->RetireQueuedDevSource(kProfile, floor.navigation_id);
  const auto retained = SeenRows(session_.get(), feed);
  ASSERT_EQ(retained.size(), 2u);
  EXPECT_EQ(retained[0].stage, "sending");
  EXPECT_EQ(retained[1].stage, "needs-source");
  EXPECT_TRUE(session_->ChangeScope(kProfile, Scope{"ada", "other"}));
  EXPECT_TRUE(SeenRows(session_.get(), feed).empty());
}

TEST_F(FeedFirstSessionTest, WorkspaceGenericClaimsStayWithTheChildAndSource) {
  auto feed = Doc("/feed/");
  feed.off_the_record = true;
  feed.workspace_window_key = base::UnguessableToken::Create();
  feed.workspace_scope = Scope{"ada", "work"};
  ASSERT_TRUE(session_->EnqueueStartupRequest(
      feed, false, "do", "Compare the notes", {}, feed.workspace_scope));
  ASSERT_TRUE(session_->EnqueueStartupRequest(
      feed, false, "do", "Write a summary", {}, feed.workspace_scope));
  auto sibling = feed;
  sibling.workspace_window_key = base::UnguessableToken::Create();
  EXPECT_FALSE(session_->BeginNextWorkspaceQueueClaim(sibling).workspace_claim);

  const auto rows = SeenRows(session_.get(), feed);
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(session_
                ->BeginWorkspaceQueueClaim(feed, rows[1].id, "queued", {},
                                           "ada", "work", feed.navigation_id)
                .send,
            QueueClaimSend::kNone);
  auto first = session_->BeginNextWorkspaceQueueClaim(feed);
  ASSERT_EQ(first.send, QueueClaimSend::kWorkspace);
  ASSERT_TRUE(first.workspace_claim);
  EXPECT_TRUE(first.page_json.empty());
  EXPECT_TRUE(first.workspace_claim->source.ends_with("/feed"));
  const auto note = base::JSONReader::ReadDict(
      first.workspace_claim->document_json, base::JSON_PARSE_RFC);
  ASSERT_TRUE(note);
  EXPECT_EQ(*note->FindString("requestId"), rows[0].id);
  EXPECT_EQ(*note->FindString("navigationId"),
            base::NumberToString(feed.navigation_id));
  EXPECT_EQ(*note->FindString("approvalProof"), first.workspace_claim->lease);
  EXPECT_FALSE(note->contains("processNonce"));
  EXPECT_FALSE(note->contains("profileNonce"));

  session_->FinishWorkspaceStartupRequest(*feed.workspace_window_key,
                                          first.workspace_claim->lease,
                                          "accepted", "renderer-receipt");
  ASSERT_EQ(SeenRows(session_.get(), feed)[0].stage, "sending");
  session_->FinishWorkspaceQueueClaim(*feed.workspace_window_key,
                                      first.workspace_claim->lease, {});
  auto checking = session_->BeginNextWorkspaceQueueClaim(feed);
  ASSERT_TRUE(checking.workspace_claim);
  EXPECT_TRUE(checking.workspace_claim->checking);
  EXPECT_TRUE(checking.workspace_claim->intent.empty());
  session_->FinishWorkspaceQueueClaim(*feed.workspace_window_key,
                                      checking.workspace_claim->lease,
                                      {.stage = "queued"});
  auto retry = session_->BeginNextWorkspaceQueueClaim(feed);
  ASSERT_TRUE(retry.workspace_claim);
  EXPECT_EQ(retry.workspace_claim->request_id,
            first.workspace_claim->request_id);
  EXPECT_EQ(retry.workspace_claim->lease, first.workspace_claim->lease);
  EXPECT_EQ(retry.workspace_claim->document_json,
            first.workspace_claim->document_json);
}

TEST_F(FeedFirstSessionTest, PendingWorkspaceCancelCannotBeClaimed) {
  auto feed = Doc("/feed");
  feed.workspace_window_key = base::UnguessableToken::Create();
  feed.workspace_scope = Scope{"ada", "work"};
  ASSERT_TRUE(session_->EnqueueStartupRequest(feed, false, "teach",
                                              "Remember the billing details",
                                              {}, feed.workspace_scope));
  const auto rows = SeenRows(session_.get(), feed);
  ASSERT_EQ(rows.size(), 1u);
  auto cancel = session_->BeginWorkspaceQueueCancel(feed, rows[0].id);
  ASSERT_TRUE(cancel);
  EXPECT_FALSE(cancel->transport);
  EXPECT_FALSE(session_->BeginNextWorkspaceQueueClaim(feed).workspace_claim);
  EXPECT_TRUE(session_->BeginWorkspaceQueueCancel(feed, rows[0].id));
  session_->FinishWorkspaceQueueCancel(*feed.workspace_window_key, rows[0].id);
  EXPECT_EQ(SeenRows(session_.get(), feed)[0].stage, "canceled");
}

TEST_F(FeedFirstSessionTest, WorkspaceAcceptIsNotSentAfterDocumentRetires) {
  auto feed = Doc("/feed");
  feed.workspace_window_key = base::UnguessableToken::Create();
  feed.workspace_scope = Scope{"ada", "work"};
  ASSERT_TRUE(session_->EnqueueStartupRequest(
      feed, false, "drop", "Compare the notes", {}, feed.workspace_scope));
  auto decision = session_->BeginNextWorkspaceQueueClaim(feed);
  ASSERT_TRUE(decision.workspace_claim);
  bool live = true;
  std::vector<std::string> posted;
  auto transport = base::BindRepeating(
      [](bool* live, std::vector<std::string>* posted, std::string_view method,
         std::string_view path, std::string body,
         base::RepeatingCallback<bool()> admit)
          -> std::optional<credential::InboundHttp> {
        if (!admit.Run()) {
          return std::nullopt;
        }
        if (method == "GET") {
          return credential::InboundHttp{
              .status = 200,
              .headers = {},
              .body = R"({"bootId":"boot","protocol":{"min":1,"max":1}})"};
        }
        posted->emplace_back(path);
        EXPECT_FALSE(body.empty());
        *live = false;
        return credential::InboundHttp{
            .status = 200, .headers = {}, .body = R"({"noted":true})"};
      },
      &live, &posted);
  auto current =
      base::BindRepeating([](const bool* flag) { return *flag; }, &live);
  decision.workspace_claim->child->Store(
      WorkspaceQueueChild{"boot", std::move(transport)});
  EXPECT_EQ(RunWorkspaceQueueClaim({}, std::move(current),
                                   std::move(*decision.workspace_claim))
                .stage,
            "checking");
  ASSERT_EQ(posted.size(), 1u);
  EXPECT_TRUE(posted.front().ends_with("/document"));
}

TEST_F(FeedFirstSessionTest,
       CancelingAnUnissuedConnectNoteFreesTheNextAttempt) {
  auto feed = Doc("/feed");
  feed.workspace_window_key = base::UnguessableToken::Create();
  feed.workspace_scope = Scope{"ada", "work"};
  ASSERT_TRUE(session_->EnqueueStartupRequest(
      feed, false, "connect", "fd3-start:telegram", {}, feed.workspace_scope));
  const auto rows = SeenRows(session_.get(), feed);
  ASSERT_EQ(rows.size(), 1u);
  auto first = session_->BeginWorkspaceQueueClaim(
      feed, rows[0].id, "queued", {}, "ada", "work", feed.navigation_id);
  ASSERT_TRUE(first.workspace_claim);
  auto obsolete_child = base::BindRepeating(
      [](std::string_view, std::string_view, std::string,
         base::RepeatingCallback<bool()>)
          -> std::optional<credential::InboundHttp> { return std::nullopt; });
  first.workspace_claim->child->Store(
      WorkspaceQueueChild{"old-boot", obsolete_child});
  EXPECT_TRUE(session_
                  ->FinishWorkspaceQueueClaim(*feed.workspace_window_key,
                                              first.workspace_claim->lease,
                                              {.stage = "queued"})
                  .empty());
  const auto cancel = session_->BeginWorkspaceQueueCancel(feed, rows[0].id);
  ASSERT_TRUE(cancel);
  EXPECT_TRUE(cancel->note_only_connect);
  EXPECT_TRUE(cancel->transport == obsolete_child);
  session_->FinishWorkspaceQueueCancel(*feed.workspace_window_key, rows[0].id);

  ASSERT_TRUE(session_->EnqueueStartupRequest(
      feed, false, "connect", "fd3-start:telegram", {}, feed.workspace_scope));
  const auto next_rows = SeenRows(session_.get(), feed);
  ASSERT_EQ(next_rows.size(), 2u);
  EXPECT_EQ(next_rows[0].stage, "canceled");
  auto next = session_->BeginWorkspaceQueueClaim(
      feed, next_rows[1].id, "queued", {}, "ada", "work", feed.navigation_id);
  ASSERT_TRUE(next.workspace_claim);
  EXPECT_NE(next.workspace_claim->request_id,
            first.workspace_claim->request_id);
  EXPECT_FALSE(next.workspace_claim->child->Read());
}

TEST_F(FeedFirstSessionTest, WorkspaceReceiptMustMatchTheRequestedScope) {
  auto feed = Doc("/feed");
  feed.workspace_window_key = base::UnguessableToken::Create();
  feed.workspace_scope = Scope{"ada", "work"};
  ASSERT_TRUE(session_->EnqueueStartupRequest(feed, false, "teach",
                                              "Remember the preference", {},
                                              feed.workspace_scope));
  auto decision = session_->BeginNextWorkspaceQueueClaim(feed);
  ASSERT_TRUE(decision.workspace_claim);
  session_->FinishWorkspaceQueueClaim(*feed.workspace_window_key,
                                      decision.workspace_claim->lease, {});
  auto check = session_->BeginNextWorkspaceQueueClaim(feed);
  ASSERT_TRUE(check.workspace_claim && check.workspace_claim->checking);
  auto transport = base::BindRepeating(
      [](const std::string& id, std::string_view method, std::string_view path,
         std::string body, base::RepeatingCallback<bool()> admit)
          -> std::optional<credential::InboundHttp> {
        EXPECT_EQ(method, "GET");
        EXPECT_TRUE(body.empty());
        EXPECT_TRUE(admit.Run());
        if (path.ends_with("/startup")) {
          return credential::InboundHttp{
              .status = 200,
              .headers = {},
              .body = R"({"bootId":"boot","protocol":{"min":1,"max":1}})"};
        }
        EXPECT_NE(path.find("/receipt?"), std::string_view::npos);
        return credential::InboundHttp{
            .status = 200,
            .headers = {},
            .body = *base::WriteJson(
                base::DictValue()
                    .Set("bootId", "boot")
                    .Set("protocol", 1)
                    .Set("requestId", id)
                    .Set("kind", "teach")
                    .Set("state", "accepted")
                    .Set("receiptId", "sibling-receipt")
                    .Set("scope", base::DictValue()
                                      .Set("principal", "ada")
                                      .Set("workspace", "sibling")))};
      },
      check.workspace_claim->request_id);
  check.workspace_claim->child->Store(
      WorkspaceQueueChild{"boot", std::move(transport)});
  EXPECT_EQ(RunWorkspaceQueueClaim({}, base::BindRepeating([] { return true; }),
                                   std::move(*check.workspace_claim))
                .stage,
            "checking");
}

TEST_F(FeedFirstSessionTest, WorkspaceRestartKeepsTheOriginalReceiptChild) {
  struct Engine {
    int boot = 1;
    int mints = 0;
    std::string committed;
    std::vector<int> notes;
    std::vector<int> receipts;
  } engine;
  const auto transport =
      base::BindRepeating([](Engine* engine, int child, std::string_view method,
                             std::string_view path, std::string payload,
                             base::RepeatingCallback<bool()> admit)
                              -> std::optional<credential::InboundHttp> {
        EXPECT_TRUE(admit.Run());
        const std::string boot = base::NumberToString(engine->boot);
        const auto response = [](int status, base::DictValue body) {
          return credential::InboundHttp{.status = status,
                                         .headers = {},
                                         .body = base::WriteJson(body).value()};
        };
        if (path.ends_with("/startup")) {
          return response(
              200, base::DictValue()
                       .Set("bootId", boot)
                       .Set("protocol",
                            base::DictValue().Set("min", 1).Set("max", 1)));
        }
        if (path.ends_with("/document")) {
          EXPECT_EQ(child, engine->boot);
          engine->notes.push_back(child);
          return response(200, base::DictValue().Set("noted", true));
        }
        if (path.ends_with("/accept")) {
          EXPECT_EQ(child, engine->boot);
          auto body = base::JSONReader::ReadDict(payload, base::JSON_PARSE_RFC);
          EXPECT_TRUE(body);
          engine->committed = body->FindString("requestId")->c_str();
          return std::nullopt;
        }
        EXPECT_EQ(method, "GET");
        EXPECT_NE(path.find("/receipt?"), std::string_view::npos);
        EXPECT_NE(path.find("boot_id=" + boot), std::string_view::npos);
        engine->receipts.push_back(child);
        if (child != 1) {
          return response(404, base::DictValue().Set("error", "not_found"));
        }
        return response(200, base::DictValue()
                                 .Set("bootId", boot)
                                 .Set("protocol", 1)
                                 .Set("requestId", engine->committed)
                                 .Set("kind", "do")
                                 .Set("state", "accepted")
                                 .Set("receiptId", "first-receipt")
                                 .Set("scope", base::DictValue()
                                                   .Set("principal", "ada")
                                                   .Set("workspace", "work")));
      });
  const auto bind_child = [&](int child) {
    return base::BindRepeating(transport, &engine, child);
  };
  WorkspaceQueueAccess access{bind_child(0),
                              base::BindRepeating(
                                  [](Engine* engine, decltype(transport) send,
                                     base::RepeatingCallback<bool()> admit) {
                                    EXPECT_TRUE(admit.Run());
                                    ++engine->mints;
                                    return base::BindRepeating(send, engine,
                                                               engine->boot);
                                  },
                                  &engine, transport)};
  auto feed = Doc("/feed");
  feed.workspace_window_key = base::UnguessableToken::Create();
  feed.workspace_scope = Scope{"ada", "work"};
  ASSERT_TRUE(session_->EnqueueStartupRequest(
      feed, false, "do", "First request", {}, feed.workspace_scope));
  const auto drain = [&] {
    auto decision = session_->BeginNextWorkspaceQueueClaim(feed);
    EXPECT_TRUE(decision.workspace_claim);
    const auto lease = decision.workspace_claim->lease;
    auto result =
        RunWorkspaceQueueClaim(access, base::BindRepeating([] { return true; }),
                               std::move(*decision.workspace_claim));
    session_->FinishWorkspaceQueueClaim(*feed.workspace_window_key, lease,
                                        result);
    return result;
  };
  EXPECT_EQ(drain().stage, "checking");
  const auto original_request = engine.committed;
  engine.boot = 2;
  ASSERT_TRUE(session_->EnqueueStartupRequest(feed, false, "do",
                                              "New request after restart", {},
                                              feed.workspace_scope));
  EXPECT_EQ(drain().receipt_id, "first-receipt");
  EXPECT_EQ(drain().stage, "checking");
  EXPECT_NE(engine.committed, original_request);
  EXPECT_EQ(engine.notes, (std::vector<int>{1, 2}));
  EXPECT_EQ(engine.receipts, (std::vector<int>{1}));
  EXPECT_EQ(engine.mints, 2);
}

TEST_F(FeedFirstSessionTest,
       WorkspaceConnectRetriesOnlyAnUnissuedNoteAfterRestart) {
  struct Engine {
    int boot = 1;
    int minted = 0;
    std::vector<int> noted;
  } engine;
  auto transport =
      base::BindRepeating([](Engine* engine, int child, std::string_view method,
                             std::string_view path, std::string payload,
                             base::RepeatingCallback<bool()> admit)
                              -> std::optional<credential::InboundHttp> {
        EXPECT_TRUE(admit.Run());
        if (path.ends_with("/startup")) {
          EXPECT_EQ(method, "GET");
          auto status = base::WriteJson(
              base::DictValue()
                  .Set("bootId", base::NumberToString(engine->boot))
                  .Set("protocol",
                       base::DictValue().Set("min", 1).Set("max", 1)));
          return credential::InboundHttp{
              .status = 200, .headers = {}, .body = status.value()};
        }
        EXPECT_EQ(method, "POST");
        EXPECT_TRUE(path.ends_with("/document"));
        EXPECT_EQ(child, engine->boot);
        const auto note =
            base::JSONReader::ReadDict(payload, base::JSON_PARSE_RFC);
        const auto* operation = note ? note->FindString("operation") : nullptr;
        EXPECT_TRUE(operation && *operation == "connect");
        engine->noted.push_back(child);
        if (child == 1) {
          return std::nullopt;
        }
        return credential::InboundHttp{
            .status = 200, .headers = {}, .body = R"({"noted":true})"};
      });
  WorkspaceQueueAccess access{base::BindRepeating(transport, &engine, 0),
                              base::BindRepeating(
                                  [](Engine* engine, decltype(transport) send,
                                     base::RepeatingCallback<bool()> admit) {
                                    EXPECT_TRUE(admit.Run());
                                    ++engine->minted;
                                    return base::BindRepeating(send, engine,
                                                               engine->boot);
                                  },
                                  &engine, transport)};
  auto feed = Doc("/feed");
  feed.workspace_window_key = base::UnguessableToken::Create();
  feed.workspace_scope = Scope{"ada", "work"};
  ASSERT_TRUE(session_->EnqueueStartupRequest(
      feed, false, "connect", "fd3-start:whatsapp", {}, feed.workspace_scope));
  const auto rows = SeenRows(session_.get(), feed);
  ASSERT_EQ(rows.size(), 1u);
  auto claim = [&] {
    return session_->BeginWorkspaceQueueClaim(
        feed, rows[0].id, "queued", {}, "ada", "work", feed.navigation_id);
  };

  auto first = claim();
  ASSERT_TRUE(first.workspace_claim);
  const auto first_lease = first.workspace_claim->lease;
  const auto failed =
      RunWorkspaceQueueClaim(access, base::BindRepeating([] { return true; }),
                             std::move(*first.workspace_claim));
  EXPECT_EQ(failed.stage, "queued");
  EXPECT_TRUE(session_
                  ->FinishWorkspaceQueueClaim(*feed.workspace_window_key,
                                              first_lease, failed)
                  .empty());

  engine.boot = 2;
  EXPECT_FALSE(session_->BeginNextWorkspaceQueueClaim(feed).workspace_claim);
  auto retry = claim();
  ASSERT_TRUE(retry.workspace_claim);
  const auto lease = retry.workspace_claim->lease;
  auto child = retry.workspace_claim->child;
  const auto noted =
      RunWorkspaceQueueClaim(access, base::BindRepeating([] { return true; }),
                             std::move(*retry.workspace_claim));
  EXPECT_EQ(noted.stage, "noted");
  const auto page =
      base::JSONReader::ReadDict(session_->FinishWorkspaceQueueClaim(
                                     *feed.workspace_window_key, lease, noted),
                                 base::JSON_PARSE_RFC);
  ASSERT_TRUE(page);
  ASSERT_TRUE(page->FindString("requestId"));
  EXPECT_EQ(*page->FindString("requestId"), rows[0].id);
  ASSERT_TRUE(child->Read());
  EXPECT_EQ(child->Read()->boot, "2");

  // Once the page has the proof, even a request to requeue it cannot issue
  // a replacement Connect. Keep the issuing child for that attempt.
  session_->FinishWorkspaceStartupRequest(*feed.workspace_window_key, lease,
                                          "queued", {});
  engine.boot = 3;
  EXPECT_FALSE(claim().workspace_claim);
  EXPECT_EQ(child->Read()->boot, "2");
  EXPECT_EQ(engine.noted, (std::vector<int>{1, 2}));
  EXPECT_EQ(engine.minted, 2);
}

TEST_F(FeedFirstSessionTest, ReauthDoesNotBlockNewFloorDevWithRetiredRows) {
  const Scope scope{"ada", "studio"};
  const auto floor = Doc("/composer");
  auto feed = Doc();
  ++feed.navigation_id;
  auto verify_scope = [&] {
    session_->NoteBearer(kProfile, std::string("sekret-token"));
    auto grant = Envelope();
    const base::Time now = base::Time::Now();
    grant.expiry = now + base::Hours(2);
    return session_->ConsumeAuthenticatedGrant(
        kProfile, grant, session_->publish_generation_for_testing(kProfile),
        now);
  };
  ASSERT_EQ(verify_scope(), StartupSession::GrantConsumeResult::kPublished);
  const auto retired_handle = Handle();
  ASSERT_TRUE(session_->EnqueueStartupRequest(
      feed, false, "do", "Retired Do request", retired_handle, scope));
  ASSERT_TRUE(session_->EnqueueStartupFloorDev(floor, scope, "old-project",
                                               "Retired Dev request"));
  const auto retired_rows = SeenRows(session_.get(), feed);
  ASSERT_EQ(retired_rows.size(), 2u);
  ASSERT_EQ(ClaimRow(session_.get(), feed, retired_rows[0].id, "queued",
                     retired_handle, feed.navigation_id)
                .send,
            QueueClaimSend::kPost);

  ASSERT_TRUE(session_->SignOut(feed, true));
  const auto retire_post = session_->BeginRetirePost(kProfile);
  ASSERT_TRUE(retire_post.started);
  session_->CompleteRetireFetch(kProfile, retire_post.retire_post_id, 200);
  ASSERT_EQ(verify_scope(), StartupSession::GrantConsumeResult::kPublished);
  const auto current_handle = Handle();
  ASSERT_NE(current_handle, retired_handle);
  EXPECT_TRUE(session_
                  ->FinishQueueClaim(kProfile, retired_rows[0].id,
                                     feed.navigation_id, feed.navigation_id,
                                     200)
                  .empty());
  ++feed.navigation_id;
  EXPECT_TRUE(SeenRows(session_.get(), feed).empty());
  EXPECT_EQ(ClaimRow(session_.get(), feed, retired_rows[1].id, "queued",
                     current_handle, feed.navigation_id)
                .send,
            QueueClaimSend::kNone);

  ASSERT_TRUE(session_->EnqueueStartupFloorDev(floor, scope, "current-project",
                                               "First current request"));
  ASSERT_TRUE(session_->EnqueueStartupFloorDev(floor, scope, "next-project",
                                               "Second current request"));
  const auto current_rows = SeenRows(session_.get(), feed);
  ASSERT_EQ(current_rows.size(), 2u);
  EXPECT_EQ(ClaimRow(session_.get(), feed, current_rows[1].id, "queued",
                     current_handle, feed.navigation_id)
                .send,
            QueueClaimSend::kNone);
  const auto claimed = ClaimRow(session_.get(), feed, current_rows[0].id,
                                "queued", current_handle, feed.navigation_id);
  ASSERT_EQ(claimed.send, QueueClaimSend::kDirectDev);
  EXPECT_NE(claimed.page_json.find("First current request"), std::string::npos);
  EXPECT_EQ(ClaimRow(session_.get(), feed, current_rows[1].id, "queued",
                     current_handle, feed.navigation_id)
                .send,
            QueueClaimSend::kNone);
}

TEST_F(FeedFirstSessionTest, DevSourceRetiredBeforeClaimPreservesTheIntent) {
  const Scope scope{"ada", "studio"};
  ASSERT_TRUE(session_->ChangeScope(kProfile, scope));
  const std::string handle = Handle();
  const auto original = Doc();
  ASSERT_TRUE(session_->EnqueueStartupRequest(original, false, "dev",
                                              "Build the status card", handle,
                                              scope, "project-1"));
  const auto queued = SeenRows(session_.get(), original);
  ASSERT_EQ(queued.size(), 1u);

  auto replacement = original;
  replacement.navigation_id += 1;
  session_->RetireQueuedDevSource(kProfile, original.navigation_id);
  const auto needs_source = SeenRows(session_.get(), replacement);
  ASSERT_EQ(needs_source.size(), 1u);
  EXPECT_EQ(needs_source[0].id, queued[0].id);
  EXPECT_EQ(needs_source[0].stage, "needs-source");
  EXPECT_FALSE(session_->RefreshStartupSource(replacement, false, queued[0].id,
                                              handle, Scope{"ada", "other"}));
  EXPECT_TRUE(session_->RefreshStartupSource(replacement, false, queued[0].id,
                                             handle, scope));
  session_->RetireQueuedDevSource(kProfile, original.navigation_id);
  const auto renewed = SeenRows(session_.get(), replacement);
  ASSERT_EQ(renewed.size(), 1u);
  EXPECT_EQ(renewed[0].id, queued[0].id);
  EXPECT_EQ(renewed[0].stage, "queued");
  EXPECT_EQ(
      session_->InspectStartupRequest(replacement, false, queued[0].id, handle),
      "Build the status card");
}

TEST_F(FeedFirstSessionTest, QueueClaimUsesTheRowAndNotARendererVerb) {
  StartupDocument home = Doc();
  home.query = "view=goals";
  const std::string handle = Handle();
  const Scope scope{"ada", "studio"};
  ASSERT_TRUE(session_->EnqueueStartupRequest(
      home, true, "drop", "first note", handle, scope));
  ASSERT_TRUE(session_->EnqueueStartupRequest(
      home, true, "drop", "second note", handle, scope));
  ASSERT_TRUE(session_->EnqueueStartupRequest(
      home, true, "teach", "teach note", handle, scope));
  const std::vector<SeenRow> rows = SeenRows(session_.get(), home);
  ASSERT_EQ(rows.size(), 3u);
  EXPECT_EQ(rows[0].id.find("q1-"), 0u);
  EXPECT_EQ(rows[0].id.find(':'), std::string::npos);
  const std::string listed = session_->ReadStartupQueue(home, true);
  EXPECT_EQ(listed.find("first note"), std::string::npos);
  EXPECT_EQ(session_->InspectStartupRequest(home, true, rows[0].id, handle),
            "first note");

  const QueueClaimDecision checking =
      ClaimRow(session_.get(), home, rows[0].id, "checking", handle,
               home.navigation_id);
  EXPECT_EQ(checking.send, QueueClaimSend::kReady);
  EXPECT_TRUE(checking.wire_json.empty());
  EXPECT_EQ(checking.page_json.find("approvalProof"), std::string::npos);
  const std::optional<base::DictValue> checking_json =
      base::JSONReader::ReadDict(checking.page_json, base::JSON_PARSE_RFC);
  ASSERT_TRUE(checking_json);
  const base::Value* checking_work = checking_json->Find("work");
  ASSERT_TRUE(checking_work);
  EXPECT_TRUE(checking_work->is_none());
  EXPECT_EQ(ClaimRow(session_.get(), home, rows[0].id, "queued", handle,
                     home.navigation_id)
                .send,
            QueueClaimSend::kNone);
  const std::string* checking_lease = checking_json->FindString("lease");
  ASSERT_TRUE(checking_lease);
  session_->FinishStartupRequest(kProfile, *checking_lease, "queued", "");

  EXPECT_EQ(ClaimRow(session_.get(), home, rows[1].id, "queued", handle,
                     home.navigation_id)
                .send,
            QueueClaimSend::kNone);
  const QueueClaimDecision teach =
      ClaimRow(session_.get(), home, rows[2].id, "queued", handle,
               home.navigation_id);
  EXPECT_EQ(teach.send, QueueClaimSend::kPost);
  EXPECT_NE(teach.wire_json.find("\"operation\":\"teach\""),
            std::string::npos);
  const std::optional<base::DictValue> teach_json =
      base::JSONReader::ReadDict(teach.page_json, base::JSON_PARSE_RFC);
  ASSERT_TRUE(teach_json);
  const std::string* teach_lease = teach_json->FindString("lease");
  ASSERT_TRUE(teach_lease);
  session_->FinishStartupRequest(kProfile, *teach_lease, "queued", "");

  const QueueClaimDecision posted =
      ClaimRow(session_.get(), home, rows[0].id, "queued", handle,
               home.navigation_id);
  EXPECT_EQ(posted.send, QueueClaimSend::kPost);
  EXPECT_NE(posted.wire_json.find("\"operation\":\"drop\""),
            std::string::npos);
  EXPECT_EQ(posted.wire_json.find("\"operation\":\"teach\""),
            std::string::npos);
  EXPECT_EQ(posted.wire_json.find("first note"), std::string::npos);
  EXPECT_NE(posted.wire_json.find("\"intentDigest\":"), std::string::npos);
  EXPECT_NE(posted.wire_json.find(session_->process_nonce()),
            std::string::npos);
  const std::optional<base::DictValue> page =
      base::JSONReader::ReadDict(posted.page_json, base::JSON_PARSE_RFC);
  ASSERT_TRUE(page);
  const base::DictValue* work = page->FindDict("work");
  ASSERT_TRUE(work);
  EXPECT_EQ(*work->FindString("text"), "first note");
  EXPECT_EQ(*work->FindString("source"),
            std::string(chrome::kPackagedMagicanUiOrigin) +
                "/home?view=goals");
  EXPECT_EQ(posted.page_json.find(session_->process_nonce()),
            std::string::npos);
  EXPECT_EQ(Context().find(session_->process_nonce()), std::string::npos);
  EXPECT_EQ(Context().find("processNonce"), std::string::npos);

  const std::string accepted = session_->FinishQueueClaim(
      kProfile, rows[0].id, posted.navigation_id, home.navigation_id, 200);
  EXPECT_NE(accepted.find("\"source\":"), std::string::npos);
  EXPECT_EQ(accepted.find(session_->process_nonce()), std::string::npos);
  const std::string* lease = page->FindString("lease");
  ASSERT_TRUE(lease);
  EXPECT_EQ(posted.page_json.find("approvalProof"), std::string::npos);
  const std::optional<base::DictValue> wire =
      base::JSONReader::ReadDict(posted.wire_json, base::JSON_PARSE_RFC);
  ASSERT_TRUE(wire);
  const std::string* proof = wire->FindString("approvalProof");
  ASSERT_TRUE(proof);
  EXPECT_EQ(*proof, *lease);
  EXPECT_FALSE(wire->FindString("approval_proof"));
  EXPECT_FALSE(wire->FindString("lease"));
  EXPECT_FALSE(wire->FindString("approval_token"));
  session_->FinishStartupRequest(kProfile, *lease, "queued", "");
  EXPECT_TRUE(session_->CancelStartupRequest(
      home, true, rows[0].id, handle));
  EXPECT_TRUE(session_->CancelStartupRequest(
      home, true, rows[1].id, handle));

  ASSERT_TRUE(session_->EnqueueStartupRequest(
      home, true, "drop", "status note", handle, scope));
  std::string status_id;
  for (const SeenRow& row : SeenRows(session_.get(), home)) {
    if (row.stage == "queued" && row.kind == "drop") {
      status_id = row.id;
    }
  }
  ASSERT_FALSE(status_id.empty());
  std::string posted_proof;
  for (const std::optional<int> status :
       {std::optional<int>(400), std::optional<int>(409),
        std::optional<int>()}) {
    const QueueClaimDecision sent =
        ClaimRow(session_.get(), home, status_id, "queued", handle,
                 home.navigation_id);
    ASSERT_EQ(sent.send, QueueClaimSend::kPost);
    const std::optional<base::DictValue> sent_wire =
        base::JSONReader::ReadDict(sent.wire_json, base::JSON_PARSE_RFC);
    ASSERT_TRUE(sent_wire);
    const std::string* sent_proof = sent_wire->FindString("approvalProof");
    ASSERT_TRUE(sent_proof);
    if (posted_proof.empty()) {
      posted_proof = *sent_proof;
    } else {
      EXPECT_EQ(*sent_proof, posted_proof);
    }
    const std::optional<base::DictValue> sent_page =
        base::JSONReader::ReadDict(sent.page_json, base::JSON_PARSE_RFC);
    ASSERT_TRUE(sent_page);
    const std::string* sent_lease = sent_page->FindString("lease");
    ASSERT_TRUE(sent_lease);
    EXPECT_EQ(*sent_lease, *sent_proof);
    EXPECT_TRUE(session_
                    ->FinishQueueClaim(kProfile, status_id, sent.navigation_id,
                                       home.navigation_id, status)
                    .empty());
    EXPECT_EQ(StageOf(SeenRows(session_.get(), home), status_id), "queued");
    EXPECT_FALSE(session_->retired_navigation_for_testing(kProfile));
  }

  const QueueClaimDecision early =
      ClaimRow(session_.get(), home, status_id, "queued", handle, 99);
  EXPECT_EQ(early.send, QueueClaimSend::kNone);
  EXPECT_FALSE(session_->retired_navigation_for_testing(kProfile));
  EXPECT_EQ(StageOf(SeenRows(session_.get(), home), status_id), "queued");

  const QueueClaimDecision minted =
      ClaimRow(session_.get(), home, status_id, "queued", handle,
               home.navigation_id);
  ASSERT_EQ(minted.send, QueueClaimSend::kPost);
  EXPECT_TRUE(session_
                  ->FinishQueueClaim(kProfile, status_id, minted.navigation_id,
                                     99, 200)
                  .empty());
  EXPECT_EQ(session_->retired_navigation_for_testing(kProfile),
            home.navigation_id);
  EXPECT_EQ(session_->InspectStartupRequest(home, true, status_id, handle),
            "status note");
  EXPECT_EQ(StageOf(SeenRows(session_.get(), home), status_id),
            "needs-source");
  const StartupSession::OfflineGrantAttempt next =
      session_->PrepareOfflineGrantAttempt(kProfile);
  EXPECT_TRUE(next.ready);
  EXPECT_NE(next.body.find("\"retiredNavigationId\":11"), std::string::npos);

  const StartupDocument drops = Doc("/drops");
  EXPECT_FALSE(IsFeedFirstDocument(drops, true));
  EXPECT_FALSE(session_->EnqueueStartupRequest(
      drops, true, "drop", "nope", handle, scope));
  EXPECT_EQ(ClaimRow(session_.get(), drops, rows[0].id, "queued", handle,
                     drops.navigation_id)
                .send,
            QueueClaimSend::kNone);
  EXPECT_FALSE(session_->AllowsSaved(drops, true, handle, "rev-1", Now()));
}

TEST_F(FeedFirstSessionTest, InFlightClaimDemotesWithoutRetiring) {
  const StartupDocument home = Doc();
  const std::string handle = Handle();
  const Scope scope{"ada", "studio"};
  ASSERT_TRUE(session_->EnqueueStartupRequest(
      home, true, "drop", "pending note", handle, scope));
  const std::vector<SeenRow> rows = SeenRows(session_.get(), home);
  ASSERT_EQ(rows.size(), 1u);
  const std::string& id = rows[0].id;
  const QueueClaimDecision sent =
      ClaimRow(session_.get(), home, id, "queued", handle, home.navigation_id);
  ASSERT_EQ(sent.send, QueueClaimSend::kPost);
  session_->DemoteSendingQueueClaims(kProfile, 99);
  EXPECT_EQ(StageOf(SeenRows(session_.get(), home), id), "sending");
  EXPECT_EQ(ClaimRow(session_.get(), home, id, "checking", handle,
                     home.navigation_id)
                .send,
            QueueClaimSend::kNone);
  session_->DemoteSendingQueueClaims(kProfile, home.navigation_id);
  EXPECT_EQ(StageOf(SeenRows(session_.get(), home), id), "checking");
  EXPECT_FALSE(session_->retired_navigation_for_testing(kProfile));
  EXPECT_EQ(session_->InspectStartupRequest(home, true, id, handle),
            "pending note");
  EXPECT_EQ(ClaimRow(session_.get(), home, id, "checking", handle,
                     home.navigation_id)
                .send,
            QueueClaimSend::kReady);
}

TEST_F(FeedFirstSessionTest, DocumentEndRecordsTheMintedNavigation) {
  const StartupDocument home = Doc();
  const std::string handle = Handle();
  const Scope scope{"ada", "studio"};
  ASSERT_TRUE(session_->EnqueueStartupRequest(
      home, true, "drop", "pending note", handle, scope));
  const std::vector<SeenRow> rows = SeenRows(session_.get(), home);
  ASSERT_EQ(rows.size(), 1u);
  const std::string& id = rows[0].id;

  // The post has not started. Discard leaves the id unset.
  const QueueClaimDecision unsent =
      ClaimRow(session_.get(), home, id, "queued", handle, home.navigation_id);
  ASSERT_EQ(unsent.send, QueueClaimSend::kPost);
  session_->DiscardUnsentQueueClaim(kProfile, id);
  EXPECT_FALSE(session_->retired_navigation_for_testing(kProfile));
  EXPECT_EQ(StageOf(SeenRows(session_.get(), home), id), "queued");

  // Document teardown after the worker post: note, then demote.
  const QueueClaimDecision sent =
      ClaimRow(session_.get(), home, id, "queued", handle, home.navigation_id);
  ASSERT_EQ(sent.send, QueueClaimSend::kPost);
  EXPECT_FALSE(session_->retired_navigation_for_testing(kProfile));
  session_->NoteRetiredNavigation(kProfile, sent.navigation_id);
  session_->DemoteSendingQueueClaims(kProfile, sent.navigation_id);
  EXPECT_EQ(session_->retired_navigation_for_testing(kProfile),
            home.navigation_id);
  EXPECT_EQ(sent.navigation_id, home.navigation_id);
  EXPECT_EQ(StageOf(SeenRows(session_.get(), home), id), "checking");
  EXPECT_EQ(session_->InspectStartupRequest(home, true, id, handle),
            "pending note");
  const StartupSession::OfflineGrantAttempt next =
      session_->PrepareOfflineGrantAttempt(kProfile);
  EXPECT_TRUE(next.ready);
  EXPECT_NE(next.body.find("\"retiredNavigationId\":11"), std::string::npos);
}

TEST_F(FeedFirstSessionTest, DocumentEndRecordsAFinishedClaim) {
  const StartupDocument home = Doc();
  const std::string handle = Handle();
  const Scope scope{"ada", "studio"};
  ASSERT_TRUE(session_->EnqueueStartupRequest(
      home, true, "drop", "noted claim", handle, scope));
  const std::vector<SeenRow> rows = SeenRows(session_.get(), home);
  ASSERT_EQ(rows.size(), 1u);
  const std::string& id = rows[0].id;
  const QueueClaimDecision sent =
      ClaimRow(session_.get(), home, id, "queued", handle, home.navigation_id);
  ASSERT_EQ(sent.send, QueueClaimSend::kPost);
  const std::string page = session_->FinishQueueClaim(
      kProfile, id, sent.navigation_id, home.navigation_id, 200);
  EXPECT_FALSE(page.empty());
  EXPECT_FALSE(session_->retired_navigation_for_testing(kProfile));
  EXPECT_EQ(StageOf(SeenRows(session_.get(), home), id), "sending");
  const std::optional<base::DictValue> json =
      base::JSONReader::ReadDict(page, base::JSON_PARSE_RFC);
  ASSERT_TRUE(json);
  const std::string* lease = json->FindString("lease");
  ASSERT_TRUE(lease);
  session_->FinishStartupRequest(kProfile, *lease, "accepted", "r1");
  EXPECT_EQ(StageOf(SeenRows(session_.get(), home), id), "accepted");
  EXPECT_FALSE(session_->retired_navigation_for_testing(kProfile));
  // QueueFinish moved the row off sending. Demote alone would not record.
  session_->NoteRetiredNavigation(kProfile, sent.navigation_id);
  session_->DemoteSendingQueueClaims(kProfile, sent.navigation_id);
  EXPECT_EQ(session_->retired_navigation_for_testing(kProfile),
            home.navigation_id);
  EXPECT_EQ(StageOf(SeenRows(session_.get(), home), id), "accepted");
}

}  // namespace
}  // namespace magican::startup
