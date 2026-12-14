// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_first_drop.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/test/values_test_util.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::welcome::first_drop {
namespace {

constexpr char kScope[] =
    R"({"engine_id":"eng-1","setup_id":"setup_1","scope_id":"abc123"})";
constexpr char kRequest[] = "0b9c2d7e-6f1a-4c3b-9e8d-7a6b5c4d3e2f";

base::DictValue Scope() {
  return base::test::ParseJsonDict(kScope);
}

base::DictValue Args(std::string_view json) {
  return base::test::ParseJsonDict(json);
}

base::DictValue WithScope(base::DictValue args) {
  args.Set("scope", Scope());
  return args;
}

std::optional<EngineReply> Reply(int status, std::string_view json) {
  return EngineReply(status, base::test::ParseJsonDict(json));
}

std::string ReceiptJson(std::string_view request_id,
                        std::string_view task_id,
                        std::string_view status = "running") {
  return std::string(R"({"scope":)") + kScope + R"(,"request_id":")" +
         std::string(request_id) + R"(","task_id":")" + std::string(task_id) +
         R"(","status":")" + std::string(status) + R"("})";
}

std::string ErrorCode(const base::DictValue& reply) {
  const auto* error = reply.FindDict("error");
  const auto* code = error ? error->FindString("code") : nullptr;
  return code ? *code : std::string();
}

std::optional<base::DictValue> OkValue(const base::DictValue& reply) {
  const auto* value = reply.FindBool("ok").value_or(false)
                          ? reply.FindDict("value")
                          : nullptr;
  return value ? std::optional<base::DictValue>(value->Clone())
               : std::nullopt;
}

TEST(WelcomeFirstDropTest, AdmitsOnlyTypedRequests) {
  const auto status = WithScope(Args("{}"));
  EXPECT_TRUE(IsValidRequest(kStatus, status));
  EXPECT_TRUE(IsValidRequest(
      kStatus, WithScope(Args(R"({"request_id":"0b9c2d7e-6f1a"})"))));
  EXPECT_TRUE(IsValidRequest(kConnectedApps, status));
  EXPECT_FALSE(IsValidRequest(kStatus, Args("{}")));

  // The scope carries exactly three bounded ids.
  auto extra = Scope();
  extra.Set("workspace", "w");
  EXPECT_FALSE(IsValidRequest(kStatus, Args("{}").Set("scope", std::move(extra))));
  auto spaced = Scope();
  spaced.Set("scope_id", "a b");
  EXPECT_FALSE(
      IsValidRequest(kStatus, Args("{}").Set("scope", std::move(spaced))));
  EXPECT_FALSE(IsValidRequest(
      kConnectedApps, WithScope(Args(R"({"request_id":"r"})"))));

  const auto text = WithScope(Args(R"({"request_id":"r1","text":"Compare"})"));
  EXPECT_TRUE(IsValidRequest(kSubmit, text));
  auto one = text.Clone();
  one.Set("page_offer_id", "OFFER1");
  EXPECT_TRUE(IsValidRequest(kSubmit, one));
  auto two = text.Clone();
  two.Set("page_offer_ids", base::test::ParseJsonList(R"(["A","B"])"));
  EXPECT_TRUE(IsValidRequest(kSubmit, two));
  auto both = two.Clone();
  both.Set("page_offer_id", "A");
  EXPECT_FALSE(IsValidRequest(kSubmit, both));
  for (std::string_view list : {R"(["A"])", R"(["A","B","C","D","E"])",
                                R"(["A","A"])", R"(["A",1])", R"(["A",""])"}) {
    auto offers = text.Clone();
    offers.Set("page_offer_ids", base::test::ParseJsonList(list));
    EXPECT_FALSE(IsValidRequest(kSubmit, offers)) << list;
  }
  EXPECT_FALSE(IsValidRequest(
      kSubmit, WithScope(Args(R"({"request_id":"r1","text":"  \n "})"))));
  EXPECT_FALSE(IsValidRequest(
      kSubmit,
      WithScope(Args(R"({"request_id":"r1"})"))
          .Set("text", std::string(kMaxTextBytes + 1, 'a'))));
  EXPECT_FALSE(IsValidRequest(
      kSubmit,
      WithScope(Args(R"({"request_id":"r1","text":"x","url":"https://a"})"))));

  EXPECT_TRUE(IsValidRequest(
      kOpen, WithScope(Args(R"({"request_id":"r1","task_id":"task_42"})"))));
  EXPECT_FALSE(IsValidRequest(
      kOpen, WithScope(Args(R"({"request_id":"r1","task_id":"42"})"))));
  EXPECT_FALSE(IsValidRequest(
      kOpen, WithScope(Args(R"({"request_id":"r1","task_id":"task_4/2"})"))));
  EXPECT_FALSE(IsValidRequest("firstDropDelete", status));
}

TEST(WelcomeFirstDropTest, KeepsChosenOfferOrder) {
  auto two = WithScope(Args(R"({"request_id":"r1","text":"x"})"));
  two.Set("page_offer_ids", base::test::ParseJsonList(R"(["B","A"])"));
  EXPECT_EQ(RequestedOfferIds(two), (std::vector<std::string>{"B", "A"}));
  auto one = WithScope(Args(R"({"request_id":"r1","text":"x"})"));
  one.Set("page_offer_id", "C");
  EXPECT_EQ(RequestedOfferIds(one), (std::vector<std::string>{"C"}));
  EXPECT_TRUE(
      RequestedOfferIds(WithScope(Args(R"({"request_id":"r1","text":"x"})")))
          .empty());
}

TEST(WelcomeFirstDropTest, BuildsEnginePathsAndBody) {
  auto status = WithScope(Args("{}"));
  EXPECT_EQ(StatusPath(status),
            "/api/magician/v2/server/setup/setup_1/first-drop?scope_id=abc123");
  status.Set("request_id", kRequest);
  EXPECT_EQ(StatusPath(status),
            std::string("/api/magician/v2/server/setup/setup_1/first-drop"
                        "?scope_id=abc123&request_id=") +
                kRequest);
  EXPECT_EQ(SubmitPath(status),
            "/api/magician/v2/server/setup/setup_1/first-drop/requests");
  EXPECT_EQ(ConnectedAppsPath(status),
            "/api/magician/v2/server/setup/setup_1/first-drop/connected-apps");

  auto submit = WithScope(Args(R"({"request_id":"r1","text":"Compare"})"));
  submit.Set("page_offer_ids", base::test::ParseJsonList(R"(["A","B"])"));
  const auto body = SubmitBody(
      submit, base::test::ParseJsonList(
                  R"([{"url":"https://a.example/x","title":"A"}])"));
  // Offer ids stay in the browser. Only bound pages reach the engine.
  EXPECT_EQ(body, WithScope(base::test::ParseJsonDict(
                      R"({"request_id":"r1","text":"Compare",
                          "pages":[{"url":"https://a.example/x","title":"A"}]})")));
  EXPECT_FALSE(SubmitBody(submit, base::ListValue()).contains("pages"));
}

TEST(WelcomeFirstDropTest, StatusAdmitsOnlyThisScopeAndKnownFields) {
  auto args = WithScope(Args("{}"));
  args.Set("request_id", kRequest);
  auto payload = base::test::ParseJsonDict(
      std::string(R"({"scope":)") + kScope + R"(,"receipt":)" +
      ReceiptJson(kRequest, "task_7", "needs_connection") + "}");
  auto* receipt = payload.FindDict("receipt");
  receipt->Set("engine_note", "internal");
  receipt->Set("connection_ask",
               base::test::ParseJsonDict(
                   R"({"app":"calendar","status":"ask","secret":"x"})"));
  receipt->Set("progress_lines",
               base::test::ParseJsonList(
                   R"([{"text":"Reading","state":"done"},
                       {"text":"Bad","state":"lost"}])"));
  const auto reply =
      StatusReply(EngineReply(200, std::move(payload)), args);
  const auto value = OkValue(reply);
  ASSERT_TRUE(value);
  const auto* admitted = value->FindDict("receipt");
  ASSERT_TRUE(admitted);
  EXPECT_FALSE(admitted->contains("engine_note"));
  EXPECT_EQ(*admitted->FindDict("connection_ask"),
            base::test::ParseJsonDict(R"({"app":"calendar","status":"ask"})"));
  EXPECT_EQ(admitted->FindList("progress_lines")->size(), 1u);
  EXPECT_FALSE(value->contains("not_admitted_request_id"));

  // A needs_connection receipt without a valid ask is not admitted.
  EXPECT_EQ(ErrorCode(StatusReply(
                Reply(200, std::string(R"({"scope":)") + kScope +
                               R"(,"receipt":)" +
                               ReceiptJson(kRequest, "task_7",
                                           "needs_connection") +
                               "}"),
                args)),
            "first_drop_outcome_unknown");
  // Another request's receipt is not this request's status.
  EXPECT_EQ(ErrorCode(StatusReply(
                Reply(200, std::string(R"({"scope":)") + kScope +
                               R"(,"receipt":)" +
                               ReceiptJson("other", "task_7") + "}"),
                args)),
            "first_drop_outcome_unknown");
  EXPECT_EQ(ErrorCode(StatusReply(
                Reply(200, R"({"scope":{"engine_id":"e","setup_id":"s",)"
                           R"("scope_id":"other"},"receipt":null})"),
                args)),
            "first_drop_outcome_unknown");
}

TEST(WelcomeFirstDropTest, StatusReportsOnlyTheAskedRequestAsFenced) {
  auto args = WithScope(Args("{}"));
  args.Set("request_id", kRequest);
  const auto fenced = std::string(R"({"scope":)") + kScope +
                      R"(,"receipt":null,"not_admitted_request_id":")" +
                      kRequest + R"("})";
  const auto value = OkValue(StatusReply(Reply(200, fenced), args));
  ASSERT_TRUE(value);
  EXPECT_TRUE(value->Find("receipt")->is_none());
  EXPECT_EQ(*value->FindString("not_admitted_request_id"), kRequest);

  const auto open =
      OkValue(StatusReply(Reply(200, fenced), WithScope(Args("{}"))));
  ASSERT_TRUE(open);
  EXPECT_FALSE(open->contains("not_admitted_request_id"));
}

TEST(WelcomeFirstDropTest, MapsEngineFailures) {
  const auto args = WithScope(Args("{}"));
  EXPECT_EQ(ErrorCode(StatusReply(std::nullopt, args)),
            "first_drop_unavailable");
  EXPECT_EQ(ErrorCode(StatusReply(Reply(404, "{}"), args)),
            "first_drop_unavailable");
  EXPECT_EQ(ErrorCode(StatusReply(Reply(401, "{}"), args)), "unauthorized");
  EXPECT_EQ(ErrorCode(StatusReply(Reply(403, "{}"), args)), "forbidden");
  EXPECT_EQ(
      ErrorCode(StatusReply(Reply(409, R"({"error":"stale_setup"})"), args)),
      "scope_changed");
  EXPECT_EQ(ErrorCode(StatusReply(EngineReply(500, std::nullopt), args)),
            "first_drop_outcome_unknown");
}

TEST(WelcomeFirstDropTest, SubmitNeverRefusesAnUnknownOutcome) {
  auto args = WithScope(Args(R"({"text":"Compare"})"));
  args.Set("request_id", kRequest);
  const auto accepted = OkValue(SubmitReply(
      Reply(202, std::string(R"({"receipt":)") +
                     ReceiptJson(kRequest, "task_9", "queued") + "}"),
      args));
  ASSERT_TRUE(accepted);
  EXPECT_EQ(*accepted->FindDict("receipt")->FindString("task_id"), "task_9");

  const auto refused =
      OkValue(SubmitReply(Reply(422, R"({"refused":"page_denied"})"), args));
  ASSERT_TRUE(refused);
  EXPECT_EQ(*refused->FindString("refused"), "page_denied");
  const auto stale =
      OkValue(SubmitReply(Reply(409, R"({"error":"stale_setup"})"), args));
  ASSERT_TRUE(stale);
  EXPECT_EQ(*stale->FindString("refused"), "scope_changed");

  // A lost, unserved or ambiguous reply may follow an admitted task.
  std::vector<std::optional<EngineReply>> unknown;
  unknown.emplace_back(std::nullopt);
  unknown.emplace_back(EngineReply(404, std::nullopt));
  unknown.emplace_back(Reply(500, R"({"refused":"unavailable"})"));
  unknown.emplace_back(Reply(200, R"({"refused":"maybe"})"));
  unknown.emplace_back(Reply(200, std::string(R"({"receipt":)") +
                                      ReceiptJson("other", "task_9") + "}"));
  for (const auto& reply : unknown) {
    EXPECT_EQ(ErrorCode(SubmitReply(reply, args)),
              "first_drop_outcome_unknown");
  }
}

TEST(WelcomeFirstDropTest, BrowserRefusalWaitsForTheFence) {
  auto args = WithScope(Args(R"({"text":"Compare"})"));
  args.Set("request_id", kRequest);
  const auto refused = OkValue(RefusedSubmitReply(
      Reply(200, std::string(R"({"scope":)") + kScope +
                     R"(,"receipt":null,"not_admitted_request_id":")" +
                     kRequest + R"("})"),
      args, "page_changed"));
  ASSERT_TRUE(refused);
  EXPECT_EQ(*refused->FindString("refused"), "page_changed");

  // An earlier attempt was admitted, so its task is returned instead.
  const auto admitted = OkValue(RefusedSubmitReply(
      Reply(200, std::string(R"({"scope":)") + kScope + R"(,"receipt":)" +
                     ReceiptJson(kRequest, "task_3") + "}"),
      args, "page_changed"));
  ASSERT_TRUE(admitted);
  EXPECT_EQ(*admitted->FindDict("receipt")->FindString("task_id"), "task_3");

  EXPECT_EQ(ErrorCode(RefusedSubmitReply(
                Reply(200, std::string(R"({"scope":)") + kScope +
                               R"(,"receipt":null})"),
                args, "page_changed")),
            "first_drop_outcome_unknown");
}

TEST(WelcomeFirstDropTest, OpensOnlyTheReadmittedTask) {
  auto args = WithScope(Args(R"({"task_id":"task_3"})"));
  args.Set("request_id", kRequest);
  const auto status = std::string(R"({"scope":)") + kScope +
                      R"(,"receipt":)" + ReceiptJson(kRequest, "task_3") + "}";
  EXPECT_EQ(OpenTarget(Reply(200, status), args),
            GURL("magican://work?view=tasks&selected=task_3"));
  args.Set("task_id", "task_4");
  EXPECT_FALSE(OpenTarget(Reply(200, status), args).has_value());
  EXPECT_FALSE(OpenTarget(std::nullopt, args).has_value());
}

TEST(WelcomeFirstDropTest, ConnectedAppsKeepKnownAppsForThisScope) {
  const auto args = WithScope(Args("{}"));
  const auto reply = ConnectedAppsReply(
      Reply(200, std::string(R"({"scope":)") + kScope +
                     R"(,"connected_apps":["slack","calendar","calendar"],)"
                     R"("checked_apps":["calendar"]})"),
      args);
  ASSERT_TRUE(reply.FindBool("ok").value_or(false));
  EXPECT_EQ(*reply.FindList("value"), base::test::ParseJsonList(R"(["calendar"])"));
  EXPECT_EQ(ErrorCode(ConnectedAppsReply(
                Reply(200, R"({"scope":{"engine_id":"e","setup_id":"s",)"
                           R"("scope_id":"x"},"connected_apps":[]})"),
                args)),
            "first_drop_outcome_unknown");
}

// AU3.first-days.25/.26: Finish carries only the Drop scope, the page's
// request id and, after a Drop, its task id.
TEST(WelcomeFirstDropTest, FinishAdmitsOnlyScopeRequestAndTask) {
  for (std::string_view operation : {kFinishComplete, kFinishReconcile}) {
    EXPECT_TRUE(IsOperation(operation));
    EXPECT_TRUE(IsFinishOperation(operation));
    EXPECT_TRUE(
        IsValidRequest(operation, WithScope(Args(R"({"request_id":"r1"})"))));
    EXPECT_TRUE(IsValidRequest(
        operation, WithScope(Args(
                       R"({"request_id":"r1","task_id":"task_first_drop_9"})"))));
    EXPECT_FALSE(IsValidRequest(operation, Args(R"({"request_id":"r1"})")));
    EXPECT_FALSE(IsValidRequest(operation, WithScope(Args("{}"))));
    EXPECT_FALSE(IsValidRequest(
        operation, WithScope(Args(R"({"request_id":"r 1"})"))));
    EXPECT_FALSE(IsValidRequest(
        operation, WithScope(Args(R"({"request_id":"r1","task_id":"9"})"))));
    EXPECT_FALSE(IsValidRequest(
        operation, WithScope(Args(R"({"request_id":"r1","task_id":null})"))));
    EXPECT_FALSE(IsValidRequest(
        operation,
        WithScope(Args(R"({"request_id":"r1","expected_revision":3})"))));
    auto extra = Scope();
    extra.Set("workspace", "w");
    EXPECT_FALSE(IsValidRequest(operation, Args(R"({"request_id":"r1"})")
                                               .Set("scope", std::move(extra))));
  }
  EXPECT_FALSE(IsFinishOperation(kSubmit));
  EXPECT_FALSE(IsOperation("finishWelcome"));
}

TEST(WelcomeFirstDropTest, BuildsFinishPaths) {
  auto args = WithScope(Args("{}"));
  args.Set("request_id", kRequest);
  EXPECT_EQ(FinishPath(kFinishComplete, args),
            "/api/magician/v2/server/setup/setup_1/finish");
  EXPECT_EQ(FinishPath(kFinishReconcile, args),
            std::string("/api/magician/v2/server/setup/setup_1/finish"
                        "?scope_id=abc123&request_id=") +
                kRequest);
  args.Set("task_id", "task_7");
  EXPECT_EQ(FinishPath(kFinishComplete, args),
            "/api/magician/v2/server/setup/setup_1/finish");
  EXPECT_EQ(FinishPath(kFinishReconcile, args),
            std::string("/api/magician/v2/server/setup/setup_1/finish"
                        "?scope_id=abc123&request_id=") +
                kRequest + "&task_id=task_7");
}

TEST(WelcomeFirstDropTest, FinishAdmitsOnlyThisReceipt) {
  auto args = WithScope(Args("{}"));
  args.Set("request_id", kRequest);
  const auto receipt = [](std::string_view request_id,
                          std::string_view tail) {
    return std::string(R"({"scope":)") + kScope + R"(,"request_id":")" +
           std::string(request_id) + "\"" + std::string(tail) + "}";
  };
  constexpr char kCompleted[] =
      R"(,"completed":true,"completed_at":1765000000123)";

  // No Drop: the receipt carries no task, and the engine's clock is kept.
  const auto done =
      OkValue(FinishReply(Reply(200, receipt(kRequest, kCompleted)),
                          kFinishComplete, args));
  ASSERT_TRUE(done);
  EXPECT_EQ(*done->FindDict("scope"), Scope());
  EXPECT_EQ(*done->FindString("request_id"), kRequest);
  EXPECT_FALSE(done->contains("task_id"));
  EXPECT_EQ(done->FindBool("completed"), true);
  EXPECT_EQ(done->FindDouble("completed_at"), 1765000000123.0);

  auto with_task = args.Clone();
  with_task.Set("task_id", "task_7");
  const auto drop = OkValue(FinishReply(
      Reply(200, receipt(kRequest, std::string(R"(,"task_id":"task_7")") +
                                       kCompleted + R"(,"note":"x")")),
      kFinishComplete, with_task));
  ASSERT_TRUE(drop);
  EXPECT_EQ(*drop->FindString("task_id"), "task_7");
  EXPECT_FALSE(drop->contains("note"));

  // Another request, task, scope or timestamp is not this Finish.
  std::vector<std::pair<std::string, const base::DictValue*>> foreign = {
      {receipt("other", kCompleted), &args},
      {receipt(kRequest, std::string(R"(,"task_id":"task_7")") + kCompleted),
       &args},
      {receipt(kRequest, std::string(R"(,"task_id":"task_8")") + kCompleted),
       &with_task},
      {receipt(kRequest, kCompleted), &with_task},
      {receipt(kRequest, R"(,"completed":true,"completed_at":0)"), &args},
      {receipt(kRequest, R"(,"completed":true,"completed_at":1.5)"), &args},
      {receipt(kRequest, R"(,"completed":true)"), &args},
      {receipt(kRequest, R"(,"completed":false,"completed_at":1)"), &args},
      {receipt(kRequest, R"(,"state":"pending")"), &args},
      {R"({"scope":{"engine_id":"e","setup_id":"setup_1","scope_id":"abc123"},)"
       R"("request_id":"0b9c2d7e-6f1a-4c3b-9e8d-7a6b5c4d3e2f",)"
       R"("completed":true,"completed_at":1})",
       &args},
  };
  for (const auto& [json, request] : foreign) {
    EXPECT_EQ(
        ErrorCode(FinishReply(Reply(200, json), kFinishComplete, *request)),
        "finish_outcome_unknown")
        << json;
  }

  // A fenced request is an answer for reconcile and a failure for complete.
  const auto fenced = receipt(kRequest, R"(,"state":"not_committed")");
  const auto reconciled =
      OkValue(FinishReply(Reply(200, fenced), kFinishReconcile, args));
  ASSERT_TRUE(reconciled);
  EXPECT_EQ(*reconciled->FindString("state"), "not_committed");
  EXPECT_FALSE(reconciled->contains("completed"));
  EXPECT_EQ(ErrorCode(FinishReply(Reply(200, fenced), kFinishComplete, args)),
            "not_committed");
  EXPECT_TRUE(OkValue(FinishReply(Reply(200, receipt(kRequest, kCompleted)),
                                  kFinishReconcile, args)));
}

TEST(WelcomeFirstDropTest, FinishMapsEngineFailures) {
  auto args = WithScope(Args("{}"));
  args.Set("request_id", kRequest);
  const auto code = [&args](std::optional<EngineReply> reply) {
    return ErrorCode(FinishReply(reply, kFinishComplete, args));
  };
  // The request may have reached the engine. Never report a refusal here.
  EXPECT_EQ(code(std::nullopt), "finish_outcome_unknown");
  EXPECT_EQ(code(EngineReply(404, std::nullopt)), "finish_outcome_unknown");
  EXPECT_EQ(code(Reply(503, R"({"error":"setup_api_unavailable"})")),
            "finish_outcome_unknown");
  EXPECT_EQ(code(Reply(409, R"({"error":"other"})")),
            "finish_outcome_unknown");
  EXPECT_EQ(code(Reply(401, R"({"error":"unauthorized"})")), "unauthorized");
  EXPECT_EQ(code(Reply(403, R"({"error":"server_admin_required"})")),
            "forbidden");
  EXPECT_EQ(code(Reply(400, R"({"error":"invalid_request"})")),
            "invalid_request");
  EXPECT_EQ(code(Reply(409, R"({"error":"stale_setup"})")), "scope_changed");
  EXPECT_EQ(code(Reply(409, R"({"error":"scope_changed"})")), "scope_changed");
  for (std::string_view kept :
       {"setup_not_ready", "first_drop_changed", "idempotency_mismatch"}) {
    EXPECT_EQ(code(Reply(409, std::string(R"({"error":")") +
                                  std::string(kept) + "\"}")),
              kept);
  }
}

}  // namespace
}  // namespace magican::welcome::first_drop
