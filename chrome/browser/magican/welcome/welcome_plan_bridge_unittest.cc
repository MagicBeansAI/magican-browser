// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_plan_bridge.h"

#include <string>
#include <string_view>
#include <utility>

#include "base/test/values_test_util.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::welcome::plan_bridge {
namespace {

constexpr char kPiece[] =
    R"({"engine_id":"eng-1","setup_id":"setup_1","expected_revision":7,)"
    R"("idempotency_key":"0b9c2d7e-6f1a-4c3b-9e8d-7a6b5c4d3e2f",)"
    R"("piece":"ai","state":"on","source":"credits"})";
constexpr char kResetRequest[] =
    R"({"engine_id":"eng-1","setup_id":"setup_1","expected_revision":7})";
constexpr char kResetConfirm[] =
    R"({"engine_id":"eng-1","setup_id":"setup_1","expected_revision":7,)"
    R"("idempotency_key":"0b9c2d7e-6f1a-4c3b-9e8d-7a6b5c4d3e2f",)"
    R"("token":"reset_0123456789abcdef0123456789abcdef"})";
constexpr char kConfirmation[] =
    R"({"reset_confirmation":{"token":"reset_0123456789abcdef0123456789abcdef",)"
    R"("setup_id":"setup_1","revision":7,"expires_at":1800000000}})";

base::DictValue Args(std::string_view json) {
  return base::test::ParseJsonDict(json);
}

TEST(WelcomePlanBridgeTest, NamesOnlyTheThreeOperations) {
  EXPECT_TRUE(IsOperation("updatePlanPiece"));
  EXPECT_TRUE(IsOperation("requestPlanReset"));
  EXPECT_TRUE(IsOperation("confirmPlanReset"));
  EXPECT_FALSE(IsOperation("plan"));
  EXPECT_FALSE(IsOperation("resetPlan"));
  EXPECT_FALSE(IsValidRequest("resetPlan", Args(kResetConfirm)));
}

TEST(WelcomePlanBridgeTest, PathMapIsExact) {
  EXPECT_EQ(Path("updatePlanPiece"), "/plans/pieces");
  EXPECT_EQ(Path("requestPlanReset"), "/plans/reset/request");
  EXPECT_EQ(Path("confirmPlanReset"), "/plans/reset/confirm");
  EXPECT_EQ(Path("plan"), "");
  EXPECT_EQ(Path("resetPlan"), "");
}

TEST(WelcomePlanBridgeTest, AdmitsWellFormedPieceUpdates) {
  EXPECT_TRUE(IsValidRequest(kUpdatePlanPiece, Args(kPiece)));
  auto without_source = Args(kPiece);
  without_source.Remove("source");
  EXPECT_TRUE(IsValidRequest(kUpdatePlanPiece, without_source));
  for (const char* piece : {"ai", "memory", "local", "reach"}) {
    auto args = Args(kPiece);
    args.Set("piece", piece);
    EXPECT_TRUE(IsValidRequest(kUpdatePlanPiece, args)) << piece;
  }
  for (const char* state : {"on", "off", "plus"}) {
    auto args = Args(kPiece);
    args.Set("state", state);
    EXPECT_TRUE(IsValidRequest(kUpdatePlanPiece, args)) << state;
  }
  for (const char* source : {"credits", "local", "byok", "linked", "magican",
                             "plus", "own", "off"}) {
    auto args = Args(kPiece);
    args.Set("source", source);
    EXPECT_TRUE(IsValidRequest(kUpdatePlanPiece, args)) << source;
  }
}

TEST(WelcomePlanBridgeTest, RefusesMalformedPieceUpdates) {
  // Whether the piece request with `key` set to `value` is admitted.
  const auto admits = [](std::string_view key, base::Value value) {
    auto args = Args(kPiece);
    args.Set(key, std::move(value));
    return IsValidRequest(kUpdatePlanPiece, args);
  };
  EXPECT_FALSE(admits("piece", base::Value("apps")));
  EXPECT_FALSE(admits("piece", base::Value("AI")));
  EXPECT_FALSE(admits("state", base::Value("required")));
  EXPECT_FALSE(admits("state", base::Value(true)));
  EXPECT_FALSE(admits("source", base::Value("openai")));
  EXPECT_FALSE(admits("source", base::Value()));
  EXPECT_FALSE(admits("expected_revision", base::Value(-1)));
  EXPECT_FALSE(admits("expected_revision", base::Value(1.5)));
  EXPECT_FALSE(admits("expected_revision", base::Value("7")));
  EXPECT_FALSE(admits("setup_id", base::Value()));
  EXPECT_FALSE(admits("setup_id", base::Value("a/b")));
  EXPECT_FALSE(admits("engine_id", base::Value("")));
  EXPECT_FALSE(admits("idempotency_key", base::Value(std::string(129, 'k'))));
  EXPECT_TRUE(admits("idempotency_key", base::Value(std::string(128, 'k'))));
  // A whole plan or any extra field is not a piece edit.
  EXPECT_FALSE(admits("choices", base::Value(base::DictValue())));
  EXPECT_FALSE(admits("account_intent", base::Value(true)));
  auto missing = Args(kPiece);
  missing.Remove("idempotency_key");
  EXPECT_FALSE(IsValidRequest(kUpdatePlanPiece, missing));
}

TEST(WelcomePlanBridgeTest, ResetRequestTakesOnlyTheScope) {
  EXPECT_TRUE(IsValidRequest(kRequestPlanReset, Args(kResetRequest)));
  auto keyed = Args(kResetRequest);
  keyed.Set("idempotency_key", "k1");
  EXPECT_FALSE(IsValidRequest(kRequestPlanReset, keyed));
  auto tokened = Args(kResetRequest);
  tokened.Set("token", "reset_1");
  EXPECT_FALSE(IsValidRequest(kRequestPlanReset, tokened));
  auto no_setup = Args(kResetRequest);
  no_setup.Set("setup_id", base::Value());
  EXPECT_FALSE(IsValidRequest(kRequestPlanReset, no_setup));
  auto no_revision = Args(kResetRequest);
  no_revision.Remove("expected_revision");
  EXPECT_FALSE(IsValidRequest(kRequestPlanReset, no_revision));
}

TEST(WelcomePlanBridgeTest, ResetConfirmNeedsTheStagedToken) {
  EXPECT_TRUE(IsValidRequest(kConfirmPlanReset, Args(kResetConfirm)));
  // A one-step reset (no token) is never forwarded.
  auto untokened = Args(kResetConfirm);
  untokened.Remove("token");
  EXPECT_FALSE(IsValidRequest(kConfirmPlanReset, untokened));
  for (const auto& token :
       {std::string(), std::string(129, 't'), std::string("reset token"),
        std::string("reset_1;drop"), std::string("reset_\xc3\xa9")}) {
    auto args = Args(kResetConfirm);
    args.Set("token", token);
    EXPECT_FALSE(IsValidRequest(kConfirmPlanReset, args)) << token;
  }
  auto numeric = Args(kResetConfirm);
  numeric.Set("token", 7);
  EXPECT_FALSE(IsValidRequest(kConfirmPlanReset, numeric));
  auto extra = Args(kResetConfirm);
  extra.Set("choices", base::DictValue());
  EXPECT_FALSE(IsValidRequest(kConfirmPlanReset, extra));
  auto unkeyed = Args(kResetConfirm);
  unkeyed.Remove("idempotency_key");
  EXPECT_FALSE(IsValidRequest(kConfirmPlanReset, unkeyed));
}

TEST(WelcomePlanBridgeTest, AdmitsOnlyThisSetupsResetConfirmation) {
  const auto request = Args(kResetRequest);
  const auto payload = Args(kConfirmation);
  const auto admitted = AdmitResetConfirmation(&payload, request);
  ASSERT_TRUE(admitted);
  EXPECT_EQ(*admitted, payload);

  EXPECT_FALSE(AdmitResetConfirmation(nullptr, request));
  const auto changed = [&](std::string_view key, base::Value value) {
    auto edited = payload.Clone();
    edited.FindDict("reset_confirmation")->Set(key, std::move(value));
    return AdmitResetConfirmation(&edited, request);
  };
  EXPECT_FALSE(changed("setup_id", base::Value("setup_2")));
  EXPECT_FALSE(changed("revision", base::Value(8)));
  EXPECT_FALSE(changed("token", base::Value("reset token")));
  EXPECT_FALSE(changed("expires_at", base::Value("soon")));
  EXPECT_FALSE(changed("url", base::Value("https://example.com/")));
  auto extra = payload.Clone();
  extra.Set("engine_id", "eng-1");
  EXPECT_FALSE(AdmitResetConfirmation(&extra, request));
  const auto snapshot = Args(
      R"({"engine_id":"eng-1","event_sequence":8,"revision":8})");
  EXPECT_FALSE(AdmitResetConfirmation(&snapshot, request));
}

}  // namespace
}  // namespace magican::welcome::plan_bridge
