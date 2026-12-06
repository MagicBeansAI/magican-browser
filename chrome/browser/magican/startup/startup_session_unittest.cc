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
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/startup/startup_exchange.h"
#include "chrome/common/magican_ui_origin.h"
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
  std::string url;
  std::string body;

  base::expected<credential::InboundHttp, std::string> Send(
      const credential::OutboundHttp& request) override {
    ++sends;
    url = request.url;
    body = request.body;
    if (!request.headers.empty()) {
      authorization = request.headers.front().second;
    }
    credential::InboundHttp http;
    http.status = 200;
    http.body = R"({"grant":null})";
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

TEST_F(FeedFirstSessionTest, OfflineExchangeStaysOffUntilTheGateOpens) {
  EXPECT_FALSE(session_->TryStartExchange(kProfile));
  session_->SetOfflineGrantsForTesting(true);
  EXPECT_TRUE(session_->TryStartExchange(kProfile));
  EXPECT_FALSE(session_->TryStartExchange(kProfile));
  session_->FinishExchange(kProfile);
  EXPECT_TRUE(session_->TryStartExchange(kProfile));
  session_->FinishExchange(kProfile);
  EXPECT_FALSE(session_->TryStartExchange(kProfile));
  session_->Touch(kOtherProfile, "profile-b");
  session_->SetOfflineGrantsForTesting(false);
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
  const std::optional<std::string> body = FetchOfflineGrantBody(
      engine, "{\"browserEpoch\":0}", &source, &transport);
  ASSERT_TRUE(body);
  EXPECT_EQ(transport.sends, 1);
  EXPECT_EQ(transport.authorization, "Bearer sekret-token");
  EXPECT_EQ(transport.body.find("sekret-token"), std::string::npos);
  EXPECT_EQ(transport.url,
            "http://127.0.0.1:3002/api/magician/v2/startup/snapshot");

  FakeGrantTransport again;
  EXPECT_FALSE(FetchOfflineGrantBody(GURL("https://evil.example/"),
                                     "{\"browserEpoch\":0}", &source, &again));
  EXPECT_EQ(again.sends, 0);
  EXPECT_FALSE(FetchOfflineGrantBody(engine, "sekret-token", &source, &again));
  EXPECT_EQ(again.sends, 0);

  const std::optional<DocumentClaim> claim = MintDocumentClaim(
      Doc(), true, "ada", "studio", "process-nonce-0001", "profile-nonce-0001",
      "req-1", "drop", "a note");
  ASSERT_TRUE(claim);
  const std::optional<int> status =
      PostDocumentClaim(engine, DocumentClaimJson(*claim), &source, &again);
  ASSERT_TRUE(status);
  EXPECT_EQ(*status, 200);
  EXPECT_NE(again.url.find("/api/magician/v2/startup/document"),
            std::string::npos);
  EXPECT_EQ(again.url.find("/startup/accept"), std::string::npos);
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

}  // namespace
}  // namespace magican::startup
