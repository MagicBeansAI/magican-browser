// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_request.h"

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::credential {
namespace {

constexpr char kDerivedAccount[] =
    "8f016cdaec80bcbf6973a9d15cf7e77d51c24ab327dcd2a8c778bda89d1b0060";
// blake3 of the WHATWG origin `https://notes.example`, not `:443`.
constexpr char kSetupAccount[] =
    "bd027d0b66663412fbc8767b5ffac2d440c6df3651bd8147ebce004ffc868dfa";
constexpr char kBearer[] = "sekret-token";
constexpr char kSetup[] = "setup-token";

class MapSource : public SessionSource {
 public:
  std::vector<std::pair<std::string, std::string>> calls;
  std::vector<std::pair<std::string, std::string>> authorizations;
  bool fail = false;
  std::string read_error;
  std::string authorize_error;
  bool authorize_missing = true;
  std::string authorize_blob;
  base::expected<std::optional<std::string>, std::string> Read(
      std::string_view service,
      std::string_view account) override {
    calls.emplace_back(service, account);
    if (!read_error.empty()) {
      return base::unexpected(read_error);
    }
    if (fail) {
      return base::unexpected(std::string("read failed"));
    }
    const std::string key = std::string(service) + "\n" + std::string(account);
    auto it = items.find(key);
    if (it == items.end()) {
      return base::ok(std::optional<std::string>());
    }
    return base::ok(std::optional<std::string>(it->second));
  }
  base::expected<std::optional<std::string>, std::string> Authorize(
      std::string_view service,
      std::string_view account) override {
    authorizations.emplace_back(service, account);
    if (!authorize_error.empty()) {
      return base::unexpected(authorize_error);
    }
    if (authorize_missing) {
      return base::ok(std::optional<std::string>());
    }
    return base::ok(std::optional<std::string>(authorize_blob));
  }
  std::map<std::string, std::string> items;
};

class ScriptedTransport : public FetchTransport {
 public:
  int calls = 0;
  OutboundHttp last;
  InboundHttp reply;
  std::optional<InboundHttp> first_reply;
  OutboundHttp first_request;
  bool fail = false;
  base::expected<InboundHttp, std::string> Send(
      const OutboundHttp& request) override {
    ++calls;
    last = request;
    if (fail) {
      return base::unexpected(std::string("down"));
    }
    if (calls == 1 && first_reply) {
      first_request = request;
      return *first_reply;
    }
    return reply;
  }
};

class FixedTcc : public TccStatusSource {
 public:
  int calls = 0;
  TccStatuses statuses;
  TccStatuses Read() override {
    ++calls;
    return statuses;
  }
};

std::string Write(base::DictValue dict) {
  return *base::WriteJsonWithOptions(
      dict, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
}

base::DictValue Parse(const std::string& json) {
  std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  EXPECT_TRUE(dict) << json;
  if (!dict) {
    return base::DictValue();
  }
  return std::move(*dict);
}

TEST(MagicanCredentialRequest, AppsOwnerHasNamedOperationsAndBodyCeiling) {
  auto request = Parse(
      R"({"op":"apps_owner","operation":"macos_cancel","body":"{\"generation\":18446744073709551615}"})");
  auto parsed = ParseAppsOwnerRequest(request.Clone());
  ASSERT_TRUE(parsed);
  EXPECT_EQ(AppsOwnerOperation::kMacosCancel, parsed->operation);
  EXPECT_EQ(R"({"generation":18446744073709551615})", parsed->body);

  request.Set("operation", "/host/apps/macos/cancel");
  EXPECT_FALSE(ParseAppsOwnerRequest(request.Clone()));
  request.Set("operation", "macos_cancel");
  request.Set("body", std::string(kMaxAppsOwnerRequestBody + 1, 'a'));
  EXPECT_FALSE(ParseAppsOwnerRequest(request.Clone()));
  request.Set("body", "{}");
  request.Set("service", "other");
  EXPECT_FALSE(ParseAppsOwnerRequest(std::move(request)));
}

TEST(MagicanCredentialRequest, AppsOwnerReplyKeepsSignedNumbersExact) {
  EXPECT_EQ(
      R"({"ok":true,"status":200,"body":{"generation":18446744073709551615}})",
      EncodeAppsOwnerReply({200, R"({"generation":18446744073709551615})"}));
  EXPECT_FALSE(Parse(EncodeAppsOwnerReply({200, "null true"}))
                   .FindBool("ok")
                   .value_or(true));
}

std::string SessionBlob() {
  base::DictValue dict;
  dict.Set("version", 1);
  dict.Set("origin", "https://notes.example");
  dict.Set("token", kBearer);
  return Write(std::move(dict));
}

std::string SetupBlob() {
  base::DictValue dict;
  dict.Set("version", 1);
  dict.Set("origin", "https://notes.example");
  dict.Set("token", kSetup);
  return Write(std::move(dict));
}

base::DictValue FetchRequest() {
  base::DictValue dict;
  dict.Set("op", "fetch");
  dict.Set("method", "POST");
  dict.Set("url", "https://notes.example/api/magician/v2/health");
  dict.Set("origin", "https://notes.example");
  return dict;
}

std::string json_error(const base::DictValue& dict) {
  const std::string* error = dict.FindString("error");
  return error ? *error : std::string();
}

std::string HeaderValue(const OutboundHttp& outbound, std::string_view name) {
  for (const auto& [key, value] : outbound.headers) {
    if (key == name) {
      return value;
    }
  }
  return std::string();
}

TEST(MagicanCredentialRequest, KeychainBearerIsAttachedAndNotReturned) {
  MapSource sessions;
  sessions.items[std::string(kEngineSessionService) + "\n" + kDerivedAccount] =
      SessionBlob();
  ScriptedTransport transport;
  FixedTcc tcc;
  transport.reply.status = 200;
  transport.reply.headers = {
      {"Content-Type", "application/json"},
      {"Authorization", std::string("Bearer ") + kBearer},
      {"Set-Cookie", "a=b"}};
  transport.reply.body = "pong";
  base::DictValue request = FetchRequest();
  request.Set("read_session", true);
  base::DictValue headers;
  headers.Set("Accept", "application/json");
  request.Set("headers", std::move(headers));
  request.Set("body", "{\"n\":1}");

  const std::string json = HandleCredentialPayload(Write(std::move(request)),
                                                   sessions, transport, tcc);
  EXPECT_EQ(json.find(kBearer), std::string::npos) << json;
  EXPECT_EQ(json.find("Bearer"), std::string::npos) << json;
  const base::DictValue dict = Parse(json);
  EXPECT_TRUE(dict.FindBool("ok").value_or(false));
  EXPECT_EQ(dict.FindInt("status").value_or(0), 200);
  EXPECT_EQ(*dict.FindString("body"), "pong");
  const base::DictValue* response_headers = dict.FindDict("headers");
  ASSERT_TRUE(response_headers);
  EXPECT_EQ(*response_headers->FindString("content-type"), "application/json");
  EXPECT_EQ(response_headers->FindString("authorization"), nullptr);
  EXPECT_EQ(response_headers->FindString("set-cookie"), nullptr);
  EXPECT_EQ(tcc.calls, 0);
  EXPECT_TRUE(sessions.authorizations.empty());
  ASSERT_EQ(sessions.calls.size(), 1u);
  EXPECT_EQ(sessions.calls[0].first, kEngineSessionService);
  EXPECT_EQ(sessions.calls[0].second, kDerivedAccount);
  ASSERT_EQ(transport.calls, 1);
  EXPECT_EQ(transport.last.method, "POST");
  EXPECT_EQ(transport.last.body, "{\"n\":1}");
  EXPECT_EQ(HeaderValue(transport.last, "authorization"),
            std::string("Bearer ") + kBearer);
  EXPECT_EQ(HeaderValue(transport.last, "accept"), "application/json");
  EXPECT_TRUE(HeaderValue(transport.last, kSetupTokenHeader).empty());
}

TEST(MagicanCredentialRequest, KeychainReadUsesOnlyTheEngineSessionService) {
  MapSource sessions;
  sessions.items[std::string(kEngineSessionService) + "\n" + kDerivedAccount] =
      SessionBlob();
  sessions.items[std::string(kEdgeService) + "\n" + kDerivedAccount] =
      "edge-secret";
  ScriptedTransport transport;
  FixedTcc tcc;
  transport.reply.status = 204;
  transport.reply.body = "";
  base::DictValue request = FetchRequest();
  request.Set("read_session", true);

  const std::string json = HandleCredentialPayload(Write(std::move(request)),
                                                   sessions, transport, tcc);
  EXPECT_EQ(json.find(kBearer), std::string::npos);
  EXPECT_EQ(json.find("edge-secret"), std::string::npos);
  ASSERT_EQ(sessions.calls.size(), 1u);
  EXPECT_EQ(sessions.calls[0].first, kEngineSessionService);
  EXPECT_EQ(sessions.calls[0].second, kDerivedAccount);
  EXPECT_EQ(HeaderValue(transport.last, "authorization"),
            std::string("Bearer ") + kBearer);
}

TEST(MagicanCredentialRequest, AdminKeychainAddsTheSetupHeader) {
  MapSource sessions;
  sessions.items[std::string(kEngineSessionService) + "\n" + kDerivedAccount] =
      SessionBlob();
  sessions.items[std::string(kSetupAdminService) + "\n" + kSetupAccount] =
      SetupBlob();
  ScriptedTransport transport;
  FixedTcc tcc;
  transport.reply.status = 200;
  transport.reply.body = "{\"ok\":true}";
  base::DictValue request = FetchRequest();
  request.Set("admin", true);
  request.Set("read_session", true);
  request.Set("read_setup", true);

  const std::string json = HandleCredentialPayload(Write(std::move(request)),
                                                   sessions, transport, tcc);
  EXPECT_EQ(json.find(kBearer), std::string::npos);
  EXPECT_EQ(json.find(kSetup), std::string::npos) << json;
  ASSERT_EQ(sessions.calls.size(), 2u);
  EXPECT_EQ(sessions.calls[0].first, kEngineSessionService);
  EXPECT_EQ(sessions.calls[1].first, kSetupAdminService);
  EXPECT_EQ(sessions.calls[0].second, kDerivedAccount);
  EXPECT_EQ(sessions.calls[1].second, kSetupAccount);
  EXPECT_EQ(HeaderValue(transport.last, kSetupTokenHeader), kSetup);
  EXPECT_EQ(HeaderValue(transport.last, "authorization"),
            std::string("Bearer ") + kBearer);
}

TEST(MagicanCredentialRequest, AdminWithoutASetupTokenDoesNotFetch) {
  MapSource sessions;
  ScriptedTransport transport;
  FixedTcc tcc;
  base::DictValue request = FetchRequest();
  request.Set("admin", true);
  const base::DictValue dict = Parse(HandleCredentialPayload(
      Write(std::move(request)), sessions, transport, tcc));
  EXPECT_FALSE(dict.FindBool("ok").value_or(true));
  EXPECT_EQ(*dict.FindString("error"),
            "This Magican server's setup token is required");
  EXPECT_EQ(transport.calls, 0);
  ASSERT_EQ(sessions.calls.size(), 1u);
  EXPECT_EQ(sessions.calls[0].first, kSetupAdminService);
  EXPECT_EQ(sessions.calls[0].second, kSetupAccount);
}

TEST(MagicanCredentialRequest, SetupReadDoesNotTouchEdgeOrIdentity) {
  MapSource sessions;
  sessions.items[std::string(kSetupAdminService) + "\n" + kSetupAccount] =
      SetupBlob();
  ScriptedTransport transport;
  FixedTcc tcc;
  transport.reply.status = 200;
  transport.reply.body = "{}";
  base::DictValue request = FetchRequest();
  request.Set("admin", true);
  request.Set("read_setup", true);
  HandleCredentialPayload(Write(std::move(request)), sessions, transport, tcc);
  ASSERT_EQ(sessions.calls.size(), 1u);
  EXPECT_EQ(sessions.calls[0].first, kSetupAdminService);
  EXPECT_EQ(sessions.calls[0].second, kSetupAccount);
  EXPECT_NE(sessions.calls[0].first, kEdgeService);
  EXPECT_NE(sessions.calls[0].first, kMacosIdentityService);
  EXPECT_NE(sessions.calls[0].first, kAndroidOwnerService);
}

TEST(MagicanCredentialRequest, CallerAuthorizationIsRejected) {
  MapSource sessions;
  ScriptedTransport transport;
  FixedTcc tcc;
  base::DictValue request = FetchRequest();
  base::DictValue headers;
  headers.Set("Authorization", "Bearer injected");
  request.Set("headers", std::move(headers));
  const base::DictValue dict = Parse(HandleCredentialPayload(
      Write(std::move(request)), sessions, transport, tcc));
  EXPECT_FALSE(dict.FindBool("ok").value_or(true));
  EXPECT_EQ(transport.calls, 0);
  EXPECT_EQ(json_error(dict),
            "Desktop API header is not allowed: authorization");
}

TEST(MagicanCredentialRequest, WrongOriginHandoffIsNotSent) {
  MapSource sessions;
  ScriptedTransport transport;
  FixedTcc tcc;
  base::DictValue blob;
  blob.Set("version", 1);
  blob.Set("origin", "https://other.example");
  blob.Set("token", kBearer);
  sessions.items[std::string(kEngineSessionService) + "\n" + kDerivedAccount] =
      Write(std::move(blob));
  base::DictValue request = FetchRequest();
  request.Set("read_session", true);
  const std::string json = HandleCredentialPayload(Write(std::move(request)),
                                                   sessions, transport, tcc);
  EXPECT_EQ(json.find(kBearer), std::string::npos);
  EXPECT_EQ(transport.calls, 0);
  EXPECT_FALSE(Parse(json).FindBool("ok").value_or(true));
}

TEST(MagicanCredentialRequest, MissingSessionStillFetches) {
  MapSource sessions;
  ScriptedTransport transport;
  FixedTcc tcc;
  transport.reply.status = 401;
  transport.reply.body = "nope";
  const std::string json =
      HandleCredentialPayload(Write(FetchRequest()), sessions, transport, tcc);
  ASSERT_EQ(transport.calls, 1);
  EXPECT_TRUE(HeaderValue(transport.last, "authorization").empty());
  EXPECT_EQ(Parse(json).FindInt("status").value_or(0), 401);
}

TEST(MagicanCredentialRequest, StoreFailureStillFetchesWithoutABearer) {
  MapSource sessions;
  sessions.fail = true;
  ScriptedTransport transport;
  FixedTcc tcc;
  transport.reply.status = 200;
  transport.reply.body = "ok";
  base::DictValue request = FetchRequest();
  request.Set("read_session", true);
  HandleCredentialPayload(Write(std::move(request)), sessions, transport, tcc);
  ASSERT_EQ(transport.calls, 1);
  EXPECT_TRUE(HeaderValue(transport.last, "authorization").empty());
  EXPECT_EQ(sessions.calls[0].first, kEngineSessionService);
  EXPECT_EQ(sessions.calls[0].second, kDerivedAccount);
}

TEST(MagicanCredentialRequest, RawSecretKeysAreMalformed) {
  MapSource sessions;
  sessions.items[std::string(kEngineSessionService) + "\n" + kDerivedAccount] =
      SessionBlob();
  ScriptedTransport transport;
  FixedTcc tcc;
  for (const char* key : {"session_encoded", "setup_encoded", "account"}) {
    base::DictValue request = FetchRequest();
    request.Set("read_session", true);
    const std::string secret =
        std::string(key) == "session_encoded" ? SessionBlob()
        : std::string(key) == "account"       ? std::string(kDerivedAccount)
                                              : SetupBlob();
    request.Set(key, secret);
    const std::string json = HandleCredentialPayload(Write(std::move(request)),
                                                     sessions, transport, tcc);
    EXPECT_EQ(json.find(kSetup), std::string::npos) << key;
    EXPECT_EQ(json.find(kBearer), std::string::npos) << key;
    EXPECT_EQ(json.find(kDerivedAccount), std::string::npos) << key;
    EXPECT_FALSE(Parse(json).FindBool("ok").value_or(true)) << key;
  }
  EXPECT_EQ(transport.calls, 0);
  EXPECT_TRUE(sessions.calls.empty());
}

TEST(MagicanCredentialRequest, OversizeBodyDoesNotFetch) {
  MapSource sessions;
  ScriptedTransport transport;
  FixedTcc tcc;
  base::DictValue request = FetchRequest();
  request.Set("body", std::string(kMaxRequestBodyBytes + 1, 'a'));
  const base::DictValue dict = Parse(HandleCredentialPayload(
      Write(std::move(request)), sessions, transport, tcc));
  EXPECT_EQ(transport.calls, 0);
  EXPECT_EQ(*dict.FindString("error"),
            "The Desktop API request exceeds its size limit");
}

TEST(MagicanCredentialRequest, RedirectBodyIsReturnedAndNotFollowed) {
  MapSource sessions;
  ScriptedTransport transport;
  FixedTcc tcc;
  transport.reply.status = 302;
  transport.reply.headers = {
      {"Location", "https://notes.example/api/magician/v2/next"}};
  transport.reply.body = "";
  const base::DictValue dict = Parse(
      HandleCredentialPayload(Write(FetchRequest()), sessions, transport, tcc));
  EXPECT_EQ(dict.FindInt("status").value_or(0), 302);
  EXPECT_EQ(*dict.FindDict("headers")->FindString("location"),
            "https://notes.example/api/magician/v2/next");
  EXPECT_EQ(transport.calls, 1);
}

TEST(MagicanCredentialRequest, StatusReadDoesNotPromptOrFetch) {
  MapSource sessions;
  ScriptedTransport transport;
  FixedTcc tcc;
  tcc.statuses.microphone = "granted";
  tcc.statuses.accessibility = "missing";
  tcc.statuses.screen_recording = "unknown";
  tcc.statuses.full_disk_access = "granted";
  const std::string json =
      HandleCredentialPayload(R"({"op":"status"})", sessions, transport, tcc);
  EXPECT_EQ(transport.calls, 0);
  EXPECT_TRUE(sessions.calls.empty());
  EXPECT_EQ(tcc.calls, 1);
  const base::DictValue dict = Parse(json);
  const base::DictValue* permissions = dict.FindDict("permissions");
  ASSERT_TRUE(permissions);
  EXPECT_EQ(*permissions->FindString("microphone"), "granted");
  EXPECT_EQ(*permissions->FindString("accessibility"), "missing");
  EXPECT_EQ(*permissions->FindString("screen_recording"), "unknown");
  EXPECT_EQ(*permissions->FindString("full_disk_access"), "granted");
  EXPECT_EQ(permissions->FindString("input_monitoring"), nullptr);
  EXPECT_EQ(permissions->FindString("automation_messages"), nullptr);
  EXPECT_EQ(permissions->FindString("speech_recognition"), nullptr);
  EXPECT_EQ(json.find("prompt"), std::string::npos);
}

TEST(MagicanCredentialRequest, UnknownOpAndForeignServiceKeyAreRejected) {
  MapSource sessions;
  ScriptedTransport transport;
  FixedTcc tcc;
  EXPECT_FALSE(Parse(HandleCredentialPayload(R"({"op":"prompt"})", sessions,
                                             transport, tcc))
                   .FindBool("ok")
                   .value_or(true));
  for (const char* service : {kEdgeService, kEdgeGatewayService}) {
    base::DictValue request = FetchRequest();
    request.Set("service", service);
    EXPECT_FALSE(Parse(HandleCredentialPayload(Write(std::move(request)),
                                               sessions, transport, tcc))
                     .FindBool("ok")
                     .value_or(true));
  }
  EXPECT_EQ(transport.calls, 0);
  EXPECT_TRUE(sessions.calls.empty());
  EXPECT_EQ(tcc.calls, 0);
}

TEST(MagicanCredentialRequest, AuthorizationRequiredDoesNotFetch) {
  MapSource sessions;
  sessions.read_error = kAuthorizationRequired;
  ScriptedTransport transport;
  FixedTcc tcc;
  base::DictValue request = FetchRequest();
  request.Set("read_session", true);
  const base::DictValue dict = Parse(HandleCredentialPayload(
      Write(std::move(request)), sessions, transport, tcc));
  EXPECT_EQ(transport.calls, 0);
  EXPECT_TRUE(sessions.authorizations.empty());
  EXPECT_EQ(json_error(dict), kAuthorizationRequired);
  EXPECT_EQ(dict.FindString("error")->find(kBearer), std::string::npos);
}

TEST(MagicanCredentialRequest, SetupAuthorizationRequiredDoesNotFetch) {
  MapSource sessions;
  sessions.read_error = kAuthorizationRequired;
  ScriptedTransport transport;
  FixedTcc tcc;
  base::DictValue request = FetchRequest();
  request.Set("admin", true);
  request.Set("read_setup", true);
  const base::DictValue dict = Parse(HandleCredentialPayload(
      Write(std::move(request)), sessions, transport, tcc));
  EXPECT_EQ(transport.calls, 0);
  EXPECT_TRUE(sessions.authorizations.empty());
  EXPECT_EQ(json_error(dict), kAuthorizationRequired);
  ASSERT_EQ(sessions.calls.size(), 1u);
  EXPECT_EQ(sessions.calls[0].first, kSetupAdminService);
  EXPECT_EQ(sessions.calls[0].second, kSetupAccount);
}

TEST(MagicanCredentialRequest, KeychainBusyDoesNotFetch) {
  MapSource sessions;
  sessions.read_error = kKeychainBusy;
  ScriptedTransport transport;
  FixedTcc tcc;
  base::DictValue request = FetchRequest();
  request.Set("read_session", true);
  const base::DictValue dict = Parse(HandleCredentialPayload(
      Write(std::move(request)), sessions, transport, tcc));
  EXPECT_EQ(transport.calls, 0);
  EXPECT_TRUE(sessions.authorizations.empty());
  EXPECT_EQ(json_error(dict), kKeychainBusy);
}

TEST(MagicanCredentialRequest, SetupKeychainBusyDoesNotFetch) {
  MapSource sessions;
  sessions.read_error = kKeychainBusy;
  ScriptedTransport transport;
  FixedTcc tcc;
  base::DictValue request = FetchRequest();
  request.Set("admin", true);
  request.Set("read_setup", true);
  const base::DictValue dict = Parse(HandleCredentialPayload(
      Write(std::move(request)), sessions, transport, tcc));
  EXPECT_EQ(transport.calls, 0);
  EXPECT_TRUE(sessions.authorizations.empty());
  EXPECT_EQ(json_error(dict), kKeychainBusy);
  EXPECT_EQ(json_error(dict).find(kAuthorizationRequired), std::string::npos);
}

TEST(MagicanCredentialRequest, AuthorizeOneItemWipesTheSecret) {
  MapSource sessions;
  sessions.authorize_missing = false;
  sessions.authorize_blob = SessionBlob();
  ScriptedTransport transport;
  FixedTcc tcc;
  base::DictValue request;
  request.Set("op", "authorize");
  request.Set("origin", "https://notes.example");
  request.Set("item", "engine_session");
  const std::string json = HandleCredentialPayload(Write(std::move(request)),
                                                   sessions, transport, tcc);
  EXPECT_EQ(json.find(kBearer), std::string::npos) << json;
  EXPECT_EQ(transport.calls, 0);
  EXPECT_TRUE(sessions.calls.empty());
  ASSERT_EQ(sessions.authorizations.size(), 1u);
  EXPECT_EQ(sessions.authorizations[0].first, kEngineSessionService);
  EXPECT_EQ(sessions.authorizations[0].second, kDerivedAccount);
  const base::DictValue dict = Parse(json);
  EXPECT_TRUE(dict.FindBool("ok").value_or(false));
  EXPECT_TRUE(dict.FindBool("authorized").value_or(false));

  sessions.authorize_blob = SetupBlob();
  base::DictValue setup;
  setup.Set("op", "authorize");
  setup.Set("origin", "https://notes.example");
  setup.Set("item", "setup_admin");
  const std::string setup_json = HandleCredentialPayload(
      Write(std::move(setup)), sessions, transport, tcc);
  EXPECT_EQ(setup_json.find(kSetup), std::string::npos) << setup_json;
  ASSERT_EQ(sessions.authorizations.size(), 2u);
  EXPECT_EQ(sessions.authorizations[1].first, kSetupAdminService);
  EXPECT_EQ(sessions.authorizations[1].second, kSetupAccount);
  EXPECT_TRUE(Parse(setup_json).FindBool("authorized").value_or(false));
}

TEST(MagicanCredentialRequest, AuthorizeCancelAndMissingAreNotSuccess) {
  MapSource sessions;
  sessions.authorize_error = "The keychain authorization was cancelled";
  ScriptedTransport transport;
  FixedTcc tcc;
  base::DictValue request;
  request.Set("op", "authorize");
  request.Set("origin", "https://notes.example");
  request.Set("item", "engine_session");
  const base::DictValue cancelled = Parse(HandleCredentialPayload(
      Write(std::move(request)), sessions, transport, tcc));
  EXPECT_FALSE(cancelled.FindBool("ok").value_or(true));
  EXPECT_EQ(json_error(cancelled), "The keychain authorization was cancelled");
  EXPECT_EQ(cancelled.FindBool("authorized"), std::nullopt);
  EXPECT_EQ(transport.calls, 0);

  sessions.authorize_error.clear();
  sessions.authorize_missing = true;
  base::DictValue missing;
  missing.Set("op", "authorize");
  missing.Set("origin", "https://notes.example");
  missing.Set("item", "setup_admin");
  const base::DictValue dict = Parse(HandleCredentialPayload(
      Write(std::move(missing)), sessions, transport, tcc));
  EXPECT_FALSE(dict.FindBool("ok").value_or(true));
  EXPECT_EQ(json_error(dict), "This Magican server's setup token is required");
  ASSERT_EQ(sessions.authorizations.size(), 2u);
  EXPECT_EQ(sessions.authorizations[1].second, kSetupAccount);
}

TEST(MagicanCredentialRequest, AuthorizeRejectsASecondItemAndASecretKey) {
  MapSource sessions;
  ScriptedTransport transport;
  FixedTcc tcc;
  base::DictValue request;
  request.Set("op", "authorize");
  request.Set("origin", "https://notes.example");
  request.Set("item", "engine_session");
  request.Set("account", kDerivedAccount);
  EXPECT_FALSE(Parse(HandleCredentialPayload(Write(std::move(request)),
                                             sessions, transport, tcc))
                   .FindBool("ok")
                   .value_or(true));
  base::DictValue edge;
  edge.Set("op", "authorize");
  edge.Set("origin", "https://notes.example");
  edge.Set("item", "edge");
  EXPECT_FALSE(Parse(HandleCredentialPayload(Write(std::move(edge)), sessions,
                                             transport, tcc))
                   .FindBool("ok")
                   .value_or(true));
  EXPECT_TRUE(sessions.authorizations.empty());
  EXPECT_EQ(transport.calls, 0);
}

ApiOrigin LoopbackEngine() {
  return *ParseApiOrigin("http://127.0.0.1:3002");
}

base::DictValue PageRequest(std::string_view path) {
  base::DictValue dict;
  dict.Set("method", "GET");
  dict.Set("url", std::string("http://127.0.0.1:3002") + std::string(path));
  dict.Set("origin", "http://127.0.0.1:3002");
  dict.Set("read_session", true);
  return dict;
}

std::string LoopbackBlob(std::string_view token) {
  base::DictValue dict;
  dict.Set("version", 1);
  dict.Set("origin", "http://127.0.0.1:3002");
  dict.Set("token", token);
  return Write(std::move(dict));
}

TEST(MagicanCredentialRequest, PageFetchUsesTheSelectedEngine) {
  const ApiOrigin selected = LoopbackEngine();
  MapSource sessions;
  sessions.items[std::string(kEngineSessionService) + "\n" +
                 EngineKeychainAccount(selected)] = LoopbackBlob(kBearer);
  ScriptedTransport transport;
  transport.reply.status = 200;
  transport.reply.body = "providers";
  const std::string json =
      HandlePageBrokerFetch(PageRequest("/api/magician/v2/media/providers"),
                            selected, sessions, transport);
  EXPECT_EQ(json.find(kBearer), std::string::npos) << json;
  const base::DictValue dict = Parse(json);
  EXPECT_TRUE(dict.FindBool("ok").value_or(false));
  EXPECT_EQ(*dict.FindString("body"), "providers");
  ASSERT_EQ(transport.calls, 1);
  EXPECT_EQ(transport.last.url,
            "http://127.0.0.1:3002/api/magician/v2/media/providers");
  EXPECT_EQ(HeaderValue(transport.last, "authorization"),
            std::string("Bearer ") + kBearer);
  EXPECT_TRUE(HeaderValue(transport.last, kSetupTokenHeader).empty());
  EXPECT_TRUE(sessions.authorizations.empty());
}

TEST(MagicanCredentialRequest,
     UnverifiedLoopbackLoginCannotRequestEnrollmentProof) {
  const ApiOrigin selected = LoopbackEngine();
  MapSource sessions;
  sessions.items[std::string(kSetupAdminService) + "\n" +
                 SetupKeychainAccount(selected)] = LoopbackBlob(kSetup);
  for (const char* challenge :
       {R"({"error":"owner_bootstrap_requires_loopback"})",
        R"({"error":"owner_bootstrap_requires_claim"})"}) {
    ScriptedTransport transport;
    transport.reply.status = 403;
    transport.reply.body = challenge;
    const std::string reply = HandleLocalEngineSignIn(
        selected, R"({"username":"owner","password":"test"})", sessions,
        transport);
    EXPECT_EQ(Parse(reply).FindInt("status"), 403);
    ASSERT_EQ(transport.calls, 1);
    EXPECT_TRUE(HeaderValue(transport.last, kSetupTokenHeader).empty());
    EXPECT_TRUE(HeaderValue(transport.last, "x-magician-setup-enrollment-proof")
                    .empty());
    EXPECT_TRUE(HeaderValue(transport.last, "x-magician-setup-claim").empty());
  }
  EXPECT_TRUE(sessions.calls.empty());
}

TEST(MagicanCredentialRequest, OwnerSocketRefusalCannotFallBackToTcp) {
  MapSource sessions;
  ScriptedTransport transport;
  const std::string reply = HandleLocalEngineSignIn(
      LoopbackEngine(), R"({"username":"owner","password":"test"})", sessions,
      transport,
      base::BindOnce([](std::string_view)
                         -> base::expected<LocalEnrollmentResult, std::string> {
        return base::unexpected(std::string("unverified local socket"));
      }));
  EXPECT_FALSE(Parse(reply).FindBool("ok").value_or(true));
  EXPECT_EQ(transport.calls, 0);
  EXPECT_TRUE(sessions.calls.empty());
}

TEST(MagicanCredentialRequest, VerifiedOwnerSocketBypassesTcp) {
  MapSource sessions;
  ScriptedTransport transport;
  const std::string reply = HandleLocalEngineSignIn(
      LoopbackEngine(), R"({"username":"owner","password":"test"})", sessions,
      transport,
      base::BindOnce([](std::string_view)
                         -> base::expected<LocalEnrollmentResult, std::string> {
        return LocalEnrollmentResult{
            .reply = R"({"ok":true,"status":201,"body":"{}"})",
            .verified_http_host = {}};
      }));
  EXPECT_EQ(Parse(reply).FindInt("status"), 201);
  EXPECT_EQ(transport.calls, 0);
}

TEST(MagicanCredentialRequest, LocalhostLoginUsesTheNativeAddressPin) {
  const auto selected = ParseApiOrigin("http://localhost:3002");
  ASSERT_TRUE(selected);
  MapSource sessions;
  for (const std::string_view host : {"127.0.0.1", "::1"}) {
    ScriptedTransport transport;
    transport.reply.status = 200;
    transport.reply.body = "{}";
    auto native = base::BindOnce(
        [](std::string_view host, std::string_view)
            -> base::expected<LocalEnrollmentResult, std::string> {
          return LocalEnrollmentResult{.reply = std::nullopt,
                                       .verified_http_host = std::string(host)};
        },
        host);
    const auto reply = HandleLocalEngineSignIn(*selected, "{}", sessions,
                                               transport, std::move(native));
    EXPECT_EQ(Parse(reply).FindInt("status"), 200);
    ASSERT_EQ(transport.calls, 1);
    EXPECT_EQ(transport.last.url,
              host == "127.0.0.1"
                  ? "http://127.0.0.1:3002/api/magician/v2/auth/login"
                  : "http://[::1]:3002/api/magician/v2/auth/login");
    EXPECT_EQ(transport.last.method, "POST");
    EXPECT_TRUE(transport.last.has_body);
  }
  EXPECT_TRUE(sessions.calls.empty());
}

TEST(MagicanCredentialRequest, LocalhostTcpLoginRequiresAnHttpAddressPin) {
  MapSource sessions;
  ScriptedTransport transport;
  const auto selected = ParseApiOrigin("http://localhost:3002");
  const auto tls = ParseApiOrigin("https://localhost:3002");
  ASSERT_TRUE(selected);
  ASSERT_TRUE(tls);
  const auto reply =
      HandleLocalEngineSignIn(*selected, "{}", sessions, transport);
  EXPECT_EQ(Parse(reply).FindBool("ok"), false);
  const auto tls_reply = HandleLocalEngineSignIn(
      *tls, "{}", sessions, transport,
      base::BindOnce([](std::string_view)
                         -> base::expected<LocalEnrollmentResult, std::string> {
        return LocalEnrollmentResult{.reply = std::nullopt,
                                     .verified_http_host = "127.0.0.1"};
      }));
  EXPECT_EQ(Parse(tls_reply).FindBool("ok"), false);
  EXPECT_EQ(transport.calls, 0);
  EXPECT_TRUE(sessions.calls.empty());
}

TEST(MagicanCredentialRequest, PageAdminFetchInjectsSetupAndHidesIt) {
  const ApiOrigin selected = LoopbackEngine();
  MapSource sessions;
  sessions.items[std::string(kEngineSessionService) + "\n" +
                 EngineKeychainAccount(selected)] = LoopbackBlob(kBearer);
  sessions.items[std::string(kSetupAdminService) + "\n" +
                 SetupKeychainAccount(selected)] = LoopbackBlob(kSetup);
  ScriptedTransport transport;
  transport.reply.status = 200;
  transport.reply.body = "{\"ok\":true}";
  base::DictValue request =
      PageRequest("/api/magician/v2/components/admin-access");
  request.Set("admin", true);
  const std::string json =
      HandlePageBrokerFetch(request, selected, sessions, transport);
  EXPECT_EQ(json.find(kBearer), std::string::npos) << json;
  EXPECT_EQ(json.find(kSetup), std::string::npos) << json;
  ASSERT_EQ(transport.calls, 1);
  EXPECT_EQ(HeaderValue(transport.last, kSetupTokenHeader), kSetup);
  EXPECT_EQ(HeaderValue(transport.last, "authorization"),
            std::string("Bearer ") + kBearer);
}

TEST(MagicanCredentialRequest, PageFetchRefusesARemoteEngine) {
  MapSource sessions;
  ScriptedTransport transport;
  const ApiOrigin remote = *ParseApiOrigin("https://notes.example");
  base::DictValue request = FetchRequest();
  request.Set("read_session", true);
  const base::DictValue dict =
      Parse(HandlePageBrokerFetch(request, remote, sessions, transport));
  EXPECT_EQ(json_error(dict), "Remote Magican authentication is unavailable");
  EXPECT_EQ(transport.calls, 0);
  EXPECT_TRUE(sessions.calls.empty());
}

TEST(MagicanCredentialRequest, PageFetchStaysOnTheSelectedOrigin) {
  const ApiOrigin selected = LoopbackEngine();
  MapSource sessions;
  ScriptedTransport transport;
  base::DictValue other_port = PageRequest("/api/magician/v2/media/providers");
  other_port.Set("url",
                 "http://127.0.0.1:3003/api/magician/v2/media/providers");
  EXPECT_EQ(json_error(Parse(HandlePageBrokerFetch(other_port, selected,
                                                   sessions, transport))),
            "Refusing a desktop request outside the selected Magican API");
  base::DictValue other_hint = PageRequest("/api/magician/v2/media/providers");
  other_hint.Set("origin", "https://notes.example");
  EXPECT_FALSE(
      Parse(HandlePageBrokerFetch(other_hint, selected, sessions, transport))
          .FindBool("ok")
          .value_or(true));
  base::DictValue fragment = PageRequest("/api/magician/v2/media/providers");
  fragment.Set("url",
               "http://127.0.0.1:3002/api/magician/v2/media/providers#x");
  EXPECT_FALSE(
      Parse(HandlePageBrokerFetch(fragment, selected, sessions, transport))
          .FindBool("ok")
          .value_or(true));
  EXPECT_EQ(transport.calls, 0);
  EXPECT_TRUE(sessions.calls.empty());
}

TEST(MagicanCredentialRequest, PageFetchRefusesTheSetupTokenFamily) {
  const ApiOrigin selected = LoopbackEngine();
  MapSource sessions;
  ScriptedTransport transport;
  const char* paths[] = {
      "/api/magician/v2/secrets/setup-token",
      "/api/magician/v2/secrets/setup-token/acknowledge",
      "/api/magician/v2/secrets/setup-token/rotate",
      "/api/magician/v2/secrets/./setup-token",
      "/api/magician/v2/media/../secrets/setup-token",
      "/api/magician/v2/secrets/setup-token%2facknowledge",
      "/api/magician/v2/secrets/setup-token%252frotate",
      "/api/magician/v2/secrets/setup-token%25252facknowledge",
      "/api/magician/v2/media/%252e%252e/secrets/setup-token",
  };
  for (const char* path : paths) {
    const std::string json =
        HandlePageBrokerFetch(PageRequest(path), selected, sessions, transport);
    const base::DictValue dict = Parse(json);
    EXPECT_FALSE(dict.FindBool("ok").value_or(true)) << path;
    EXPECT_EQ(json_error(dict),
              "Refusing a desktop request outside the selected Magican API")
        << path;
  }
  EXPECT_EQ(transport.calls, 0);
  EXPECT_TRUE(sessions.calls.empty());
}

TEST(MagicanCredentialRequest, PageFetchKeepsASameOriginQuery) {
  const ApiOrigin selected = LoopbackEngine();
  MapSource sessions;
  ScriptedTransport transport;
  transport.reply.status = 200;
  transport.reply.body = "[]";
  const std::string json = HandlePageBrokerFetch(
      PageRequest("/api/magician/v2/chat/sessions/abc?workspace=1"), selected,
      sessions, transport);
  EXPECT_TRUE(Parse(json).FindBool("ok").value_or(false));
  ASSERT_EQ(transport.calls, 1);
  EXPECT_EQ(
      transport.last.url,
      "http://127.0.0.1:3002/api/magician/v2/chat/sessions/abc?workspace=1");
}

TEST(MagicanCredentialRequest, PageFetchKeepsAnEncodedSlashInAnId) {
  const ApiOrigin selected = LoopbackEngine();
  MapSource sessions;
  ScriptedTransport transport;
  transport.reply.status = 200;
  transport.reply.body = "{}";
  const std::string json = HandlePageBrokerFetch(
      PageRequest("/api/magician/v2/chat/sessions/abc%2Fdef"), selected,
      sessions, transport);
  EXPECT_TRUE(Parse(json).FindBool("ok").value_or(false));
  ASSERT_EQ(transport.calls, 1);
  EXPECT_EQ(transport.last.url,
            "http://127.0.0.1:3002/api/magician/v2/chat/sessions/abc%2Fdef");
}

TEST(MagicanCredentialRequest, PageFetchDoesNotFollowARedirect) {
  const ApiOrigin selected = LoopbackEngine();
  MapSource sessions;
  ScriptedTransport transport;
  transport.reply.status = 302;
  transport.reply.headers = {{"Location", "https://evil.example/steal"}};
  transport.reply.body = kBearer;
  const std::string json =
      HandlePageBrokerFetch(PageRequest("/api/magician/v2/media/providers"),
                            selected, sessions, transport);
  EXPECT_EQ(transport.calls, 1);
  EXPECT_EQ(json.find(kBearer), std::string::npos) << json;
  EXPECT_EQ(json.find("evil.example"), std::string::npos) << json;
  EXPECT_EQ(json.find("location"), std::string::npos) << json;
  EXPECT_EQ(json_error(Parse(json)),
            "The Magican API redirect was not followed");
}

TEST(MagicanCredentialRequest, PageFetchKeepsAuthorizationRequired) {
  const ApiOrigin selected = LoopbackEngine();
  MapSource sessions;
  sessions.read_error = kAuthorizationRequired;
  ScriptedTransport transport;
  const base::DictValue dict = Parse(
      HandlePageBrokerFetch(PageRequest("/api/magician/v2/media/providers"),
                            selected, sessions, transport));
  EXPECT_EQ(json_error(dict), kAuthorizationRequired);
  EXPECT_EQ(transport.calls, 0);
}

TEST(MagicanCredentialRequest, PageAdminFetchRequiresSetup) {
  const ApiOrigin selected = LoopbackEngine();
  MapSource sessions;
  ScriptedTransport transport;
  base::DictValue request =
      PageRequest("/api/magician/v2/components/admin-access");
  request.Set("admin", true);
  const base::DictValue dict =
      Parse(HandlePageBrokerFetch(request, selected, sessions, transport));
  EXPECT_EQ(json_error(dict), "This Magican server's setup token is required");
  EXPECT_EQ(transport.calls, 0);
}

TEST(MagicanCredentialRequest, SignedSocketStillFetchesTheSetupToken) {
  MapSource sessions;
  ScriptedTransport transport;
  FixedTcc tcc;
  transport.reply.status = 200;
  transport.reply.body = "{\"available\":false}";
  base::DictValue request = FetchRequest();
  request.Set("url",
              "https://notes.example/api/magician/v2/secrets/setup-token");
  request.Set("read_session", true);
  const base::DictValue dict = Parse(HandleCredentialPayload(
      Write(std::move(request)), sessions, transport, tcc));
  EXPECT_TRUE(dict.FindBool("ok").value_or(false));
  EXPECT_EQ(transport.calls, 1);
  EXPECT_EQ(transport.last.url,
            "https://notes.example/api/magician/v2/secrets/setup-token");
}

TEST(MagicanCredentialRequest, TransportFailureHidesTheDetail) {
  MapSource sessions;
  ScriptedTransport transport;
  FixedTcc tcc;
  transport.fail = true;
  const base::DictValue dict = Parse(
      HandleCredentialPayload(Write(FetchRequest()), sessions, transport, tcc));
  EXPECT_EQ(*dict.FindString("error"),
            "Desktop could not reach the Magican API");
  EXPECT_EQ(dict.FindString("error")->find("down"), std::string::npos);
}

}  // namespace
}  // namespace magican::credential
