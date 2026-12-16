// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_first_drop.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <set>
#include <utility>

#include "base/strings/strcat.h"
#include "base/strings/string_util.h"

namespace magican::welcome::first_drop {
namespace {

constexpr char kSetupPath[] = "/api/magician/v2/server/setup/";
constexpr size_t kMaxIdBytes = 128;
constexpr size_t kMaxDisplayBytes = 500;
constexpr size_t kMaxProgressLines = 20;

bool OneOf(std::string_view value,
           std::initializer_list<std::string_view> choices) {
  return std::ranges::find(choices, value) != choices.end();
}

bool IsId(std::string_view value, size_t maximum = kMaxIdBytes) {
  return !value.empty() && value.size() <= maximum &&
         std::ranges::all_of(value, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_';
         });
}

bool IsId(const base::Value* value) {
  return value && value->is_string() && IsId(value->GetString());
}

bool IsTaskId(std::string_view value) {
  constexpr std::string_view kPrefix = "task_";
  return value.starts_with(kPrefix) &&
         IsId(value.substr(kPrefix.size()), kMaxIdBytes);
}

bool IsScope(const base::Value* value) {
  if (!value || !value->is_dict()) {
    return false;
  }
  const auto& scope = value->GetDict();
  return scope.size() == 3 && IsId(scope.Find("engine_id")) &&
         IsId(scope.Find("setup_id")) && IsId(scope.Find("scope_id"));
}

bool IsText(const base::Value* value) {
  if (!value || !value->is_string()) {
    return false;
  }
  const auto& text = value->GetString();
  return !text.empty() && text.size() <= kMaxTextBytes &&
         base::IsStringUTF8(text) && text.find('\0') == std::string::npos &&
         !base::TrimWhitespaceASCII(text, base::TRIM_ALL).empty();
}

bool IsDisplayText(const std::string* text) {
  return text && !text->empty() && text->size() <= kMaxDisplayBytes &&
         base::IsStringUTF8(*text) && text->find('\0') == std::string::npos;
}

bool IsOfferList(const base::Value* value) {
  if (!value || !value->is_list()) {
    return false;
  }
  const auto& offers = value->GetList();
  if (offers.size() < kMinCompared || offers.size() > kMaxCompared) {
    return false;
  }
  std::set<std::string_view> seen;
  for (const auto& offer : offers) {
    if (!offer.is_string() || !IsOfferId(offer.GetString()) ||
        !seen.insert(offer.GetString()).second) {
      return false;
    }
  }
  return true;
}

base::DictValue Ok(base::Value value) {
  return base::DictValue().Set("ok", true).Set("value", std::move(value));
}

base::DictValue Unknown() {
  return Error("first_drop_outcome_unknown",
               "Couldn’t confirm the Drop on the current engine.");
}

bool SameScope(const base::DictValue& payload, const base::DictValue& scope) {
  const auto* replied = payload.FindDict("scope");
  return replied && *replied == scope;
}

base::DictValue FinishUnknown() {
  return Error("finish_outcome_unknown",
               "Couldn’t confirm Finish on the current engine.");
}

// Unix milliseconds. JSON integers past 32 bits parse as doubles.
bool IsTimestamp(const base::Value* value) {
  const auto ms = value ? value->GetIfDouble() : std::nullopt;
  return ms && *ms > 0 && *ms <= 9007199254740991.0 && std::trunc(*ms) == *ms;
}

// A failure shared by every First Drop read. `std::nullopt` lets the caller
// map a reply that carries a JSON body.
std::optional<base::DictValue> EngineError(
    const std::optional<EngineReply>& reply) {
  if (!reply || reply->status == 404) {
    return Error("first_drop_unavailable",
                 "First Drop isn’t available on the current engine.");
  }
  if (reply->status == 401 || reply->status == 403) {
    return Error(reply->status == 401 ? "unauthorized" : "forbidden",
                 "Sign in as an administrator on the selected engine.");
  }
  const auto* code =
      reply->payload ? reply->payload->FindString("error") : nullptr;
  if (reply->status == 409 && code &&
      OneOf(*code, {"stale_setup", "scope_changed"})) {
    return Error("scope_changed",
                 "Your setup workspace changed. Check it before sending.");
  }
  if (!reply->payload) {
    return Unknown();
  }
  return std::nullopt;
}

}  // namespace

EngineReply::EngineReply() = default;
EngineReply::EngineReply(int http_status,
                         std::optional<base::DictValue> body)
    : status(http_status), payload(std::move(body)) {}
EngineReply::EngineReply(EngineReply&&) = default;
EngineReply& EngineReply::operator=(EngineReply&&) = default;
EngineReply::~EngineReply() = default;

base::DictValue Error(std::string_view code, std::string_view message) {
  return base::DictValue().Set("ok", false).Set(
      "error", base::DictValue().Set("code", code).Set("message", message));
}

bool IsOperation(std::string_view operation) {
  return operation == kStatus || operation == kSubmit || operation == kOpen ||
         operation == kConnectedApps || IsFinishOperation(operation);
}

bool IsFinishOperation(std::string_view operation) {
  return operation == kFinishComplete || operation == kFinishReconcile;
}

bool IsOfferId(std::string_view id) {
  return IsId(id);
}

bool IsValidRequest(std::string_view operation, const base::DictValue& args) {
  if (!IsScope(args.Find("scope"))) {
    return false;
  }
  const auto* request_id = args.Find("request_id");
  if (operation == kConnectedApps) {
    return args.size() == 1;
  }
  if (IsFinishOperation(operation)) {
    // `task_id` names the admitted First Drop. Finish without a Drop omits it.
    const auto* task_id = args.Find("task_id");
    return args.size() == (task_id ? 3u : 2u) && IsId(request_id) &&
           (!task_id ||
            (task_id->is_string() && IsTaskId(task_id->GetString())));
  }
  if (operation == kStatus) {
    return args.size() == (request_id ? 2u : 1u) &&
           (!request_id || IsId(request_id));
  }
  if (operation == kOpen) {
    const auto* task_id = args.FindString("task_id");
    return args.size() == 3 && IsId(request_id) && task_id &&
           IsTaskId(*task_id);
  }
  if (operation != kSubmit || !IsId(request_id) ||
      !IsText(args.Find("text"))) {
    return false;
  }
  const auto* offer = args.Find("page_offer_id");
  const auto* offers = args.Find("page_offer_ids");
  // One tab, two to four chosen tabs, or no page. Never both fields.
  if (offer && offers) {
    return false;
  }
  return args.size() == (offer || offers ? 4u : 3u) &&
         (!offer || (offer->is_string() && IsOfferId(offer->GetString()))) &&
         (!offers || IsOfferList(offers));
}

std::vector<std::string> RequestedOfferIds(const base::DictValue& submit) {
  std::vector<std::string> ids;
  if (const auto* offer = submit.FindString("page_offer_id")) {
    ids.push_back(*offer);
  } else if (const auto* offers = submit.FindList("page_offer_ids")) {
    for (const auto& id : *offers) {
      ids.push_back(id.GetString());
    }
  }
  return ids;
}

std::string StatusPath(const base::DictValue& args) {
  const auto& scope = *args.FindDict("scope");
  const auto* request_id = args.FindString("request_id");
  // Every query value passed IsId, so none needs escaping.
  return base::StrCat({kSetupPath, *scope.FindString("setup_id"),
                       "/first-drop?scope_id=", *scope.FindString("scope_id"),
                       request_id ? "&request_id=" : "",
                       request_id ? std::string_view(*request_id)
                                  : std::string_view()});
}

std::string SubmitPath(const base::DictValue& args) {
  return base::StrCat({kSetupPath,
                       *args.FindDict("scope")->FindString("setup_id"),
                       "/first-drop/requests"});
}

std::string ConnectedAppsPath(const base::DictValue& args) {
  return base::StrCat({kSetupPath,
                       *args.FindDict("scope")->FindString("setup_id"),
                       "/first-drop/connected-apps"});
}

std::string FinishPath(std::string_view operation,
                       const base::DictValue& args) {
  const auto& scope = *args.FindDict("scope");
  std::string path =
      base::StrCat({kSetupPath, *scope.FindString("setup_id"), "/finish"});
  if (operation == kFinishReconcile) {
    // Every query value passed IsId, so none needs escaping.
    base::StrAppend(&path, {"?scope_id=", *scope.FindString("scope_id"),
                            "&request_id=", *args.FindString("request_id")});
    if (const auto* task_id = args.FindString("task_id")) {
      base::StrAppend(&path, {"&task_id=", *task_id});
    }
  }
  return path;
}

base::DictValue SubmitBody(const base::DictValue& args, base::ListValue pages) {
  base::DictValue body = base::DictValue()
                             .Set("scope", args.FindDict("scope")->Clone())
                             .Set("request_id", *args.FindString("request_id"))
                             .Set("text", *args.FindString("text"));
  if (!pages.empty()) {
    body.Set("pages", std::move(pages));
  }
  return body;
}

base::DictValue NoteQuizSubmitBody(const base::DictValue& args,
                                   base::DictValue note_quiz) {
  return base::DictValue()
      .Set("scope", args.FindDict("scope")->Clone())
      .Set("request_id", *args.FindString("request_id"))
      .Set("text", *args.FindString("text"))
      .Set("note_quiz", std::move(note_quiz));
}

std::optional<base::DictValue> AdmitReceipt(const base::Value* value,
                                            const base::DictValue& scope,
                                            const std::string* request_id,
                                            const std::string* task_id) {
  if (!value || !value->is_dict()) {
    return std::nullopt;
  }
  const auto& receipt = value->GetDict();
  const auto* receipt_scope = receipt.FindDict("scope");
  const auto* id = receipt.FindString("request_id");
  const auto* task = receipt.FindString("task_id");
  const auto* status = receipt.FindString("status");
  if (!receipt_scope || *receipt_scope != scope || !id || id->empty() ||
      id->size() > kMaxIdBytes || (request_id && *id != *request_id) ||
      !task || !IsTaskId(*task) || (task_id && *task != *task_id) ||
      !status ||
      !OneOf(*status, {"queued", "running", "needs_review", "needs_connection",
                       "completed", "failed", "cancelled"})) {
    return std::nullopt;
  }
  base::DictValue admitted = base::DictValue()
                                 .Set("scope", scope.Clone())
                                 .Set("request_id", *id)
                                 .Set("task_id", *task)
                                 .Set("status", *status);
  if (const auto* lines = receipt.FindList("progress_lines")) {
    base::ListValue kept;
    for (const auto& line : *lines) {
      const auto* entry = line.GetIfDict();
      const auto* text = entry ? entry->FindString("text") : nullptr;
      const auto* state = entry ? entry->FindString("state") : nullptr;
      if (kept.size() < kMaxProgressLines && IsDisplayText(text) && state &&
          OneOf(*state, {"done", "current", "todo", "fail"})) {
        kept.Append(base::DictValue().Set("text", *text).Set("state", *state));
      }
    }
    admitted.Set("progress_lines", std::move(kept));
  }
  const auto* ask = receipt.FindDict("connection_ask");
  const auto* app = ask ? ask->FindString("app") : nullptr;
  const auto* ask_status = ask ? ask->FindString("status") : nullptr;
  const bool valid_ask =
      app && OneOf(*app, {"calendar", "gmail"}) && ask_status &&
      OneOf(*ask_status, {"ask", "wait", "expired", "off", "no_route"});
  if (*status == "needs_connection" && !valid_ask) {
    return std::nullopt;
  }
  if (valid_ask) {
    base::DictValue kept =
        base::DictValue().Set("app", *app).Set("status", *ask_status);
    for (std::string_view key : {"route", "account_email", "scope_summary",
                                 "policy_summary", "attempt_id"}) {
      const auto* text = ask->FindString(key);
      if (IsDisplayText(text)) {
        kept.Set(key, *text);
      }
    }
    admitted.Set("connection_ask", std::move(kept));
  }
  return admitted;
}

base::DictValue StatusReply(const std::optional<EngineReply>& reply,
                            const base::DictValue& args) {
  if (auto error = EngineError(reply)) {
    return std::move(*error);
  }
  const auto& scope = *args.FindDict("scope");
  const auto* request_id = args.FindString("request_id");
  const auto& payload = *reply->payload;
  if (reply->status != 200 || !SameScope(payload, scope)) {
    return Unknown();
  }
  base::DictValue value = base::DictValue().Set("scope", scope.Clone());
  const auto* receipt = payload.Find("receipt");
  if (receipt && !receipt->is_none()) {
    auto admitted = AdmitReceipt(receipt, scope, request_id, nullptr);
    if (!admitted) {
      return Unknown();
    }
    value.Set("receipt", std::move(*admitted));
    return Ok(base::Value(std::move(value)));
  }
  value.Set("receipt", base::Value());
  // Only the request this read asked about can be reported as fenced.
  const auto* fenced = payload.FindString("not_admitted_request_id");
  if (fenced && request_id && *fenced == *request_id) {
    value.Set("not_admitted_request_id", *fenced);
  }
  return Ok(base::Value(std::move(value)));
}

base::DictValue SubmitReply(const std::optional<EngineReply>& reply,
                            const base::DictValue& args) {
  if (!reply || reply->status == 404 || !reply->payload) {
    // The request may have reached the engine. Never report a refusal here.
    return Unknown();
  }
  if (auto error = EngineError(reply)) {
    const auto* code = error->FindDict("error")->FindString("code");
    if (*code == "scope_changed") {
      return Ok(base::Value(base::DictValue().Set("refused", "scope_changed")));
    }
    return std::move(*error);
  }
  const auto& payload = *reply->payload;
  if (reply->status >= 200 && reply->status < 300) {
    auto receipt =
        AdmitReceipt(payload.Find("receipt"), *args.FindDict("scope"),
                     args.FindString("request_id"), nullptr);
    if (receipt) {
      return Ok(
          base::Value(base::DictValue().Set("receipt", std::move(*receipt))));
    }
  }
  const auto* refused = payload.FindString("refused");
  if (refused && reply->status < 500 &&
      OneOf(*refused,
            {"page_denied", "page_changed", "scope_changed", "unavailable"})) {
    return Ok(base::Value(base::DictValue().Set("refused", *refused)));
  }
  return Unknown();
}

base::DictValue RefusedSubmitReply(const std::optional<EngineReply>& reply,
                                   const base::DictValue& args,
                                   std::string_view refusal) {
  base::DictValue status = StatusReply(reply, args);
  const auto* value = status.FindDict("value");
  if (!status.FindBool("ok").value_or(false) || !value) {
    return Unknown();
  }
  if (const auto* receipt = value->FindDict("receipt")) {
    return Ok(
        base::Value(base::DictValue().Set("receipt", receipt->Clone())));
  }
  if (value->FindString("not_admitted_request_id")) {
    return Ok(base::Value(base::DictValue().Set("refused", refusal)));
  }
  return Unknown();
}

base::DictValue ConnectedAppsReply(const std::optional<EngineReply>& reply,
                                   const base::DictValue& args) {
  if (auto error = EngineError(reply)) {
    return std::move(*error);
  }
  const auto& payload = *reply->payload;
  const auto* apps = payload.FindList("connected_apps");
  if (reply->status != 200 || !SameScope(payload, *args.FindDict("scope")) ||
      !apps) {
    return Unknown();
  }
  base::ListValue connected;
  for (std::string_view app : {"calendar", "gmail"}) {
    if (std::ranges::any_of(*apps, [app](const base::Value& entry) {
          return entry.is_string() && entry.GetString() == app;
        })) {
      connected.Append(app);
    }
  }
  return Ok(base::Value(std::move(connected)));
}

base::DictValue FinishReply(const std::optional<EngineReply>& reply,
                            std::string_view operation,
                            const base::DictValue& args) {
  // A lost or unreadable reply may follow a committed Finish. The page keeps
  // its request id; the engine replays the same receipt for it.
  if (!reply) {
    return FinishUnknown();
  }
  if (reply->status == 401 || reply->status == 403) {
    return Error(reply->status == 401 ? "unauthorized" : "forbidden",
                 "Sign in as an administrator on the selected engine.");
  }
  if (!reply->payload) {
    return FinishUnknown();
  }
  const auto& payload = *reply->payload;
  if (reply->status == 400) {
    return Error("invalid_request", "The engine refused that Finish request.");
  }
  const auto* code = payload.FindString("error");
  if (reply->status == 409 && code) {
    if (OneOf(*code, {"stale_setup", "scope_changed"})) {
      return Error("scope_changed",
                   "Your setup workspace changed. Check it before finishing.");
    }
    if (*code == "setup_not_ready") {
      return Error(*code, "Setup isn’t ready to finish yet.");
    }
    if (*code == "first_drop_changed") {
      return Error(*code,
                   "Your first Drop changed. Check it before finishing.");
    }
    if (*code == "idempotency_mismatch") {
      return Error(*code, "This Finish was sent for another Drop. Check the "
                          "earlier Finish.");
    }
  }
  const auto& scope = *args.FindDict("scope");
  const auto& request_id = *args.FindString("request_id");
  const auto* task_id = args.FindString("task_id");
  const auto* replied_request = payload.FindString("request_id");
  const auto* replied_task = payload.Find("task_id");
  const bool same_task =
      task_id ? replied_task && replied_task->is_string() &&
                    replied_task->GetString() == *task_id
              : !replied_task;
  if (reply->status != 200 || !SameScope(payload, scope) || !replied_request ||
      *replied_request != request_id || !same_task) {
    return FinishUnknown();
  }
  base::DictValue receipt = base::DictValue()
                                .Set("scope", scope.Clone())
                                .Set("request_id", request_id);
  if (task_id) {
    receipt.Set("task_id", *task_id);
  }
  const auto* completed_at = payload.Find("completed_at");
  if (payload.FindBool("completed") == true && !payload.contains("state") &&
      IsTimestamp(completed_at)) {
    receipt.Set("completed", true)
        .Set("completed_at", completed_at->GetDouble());
    return Ok(base::Value(std::move(receipt)));
  }
  const auto* state = payload.FindString("state");
  if (state && *state == "not_committed" && !payload.contains("completed") &&
      !payload.contains("completed_at")) {
    // The engine fenced this request id. Only reconcile reports that as an
    // answer; the page starts a new Finish with a new request id.
    if (operation == kFinishReconcile) {
      receipt.Set("state", "not_committed");
      return Ok(base::Value(std::move(receipt)));
    }
    return Error("not_committed",
                 "This Finish was stopped earlier. Start Finish again.");
  }
  return FinishUnknown();
}

std::optional<GURL> OpenTarget(const std::optional<EngineReply>& reply,
                               const base::DictValue& args) {
  if (EngineError(reply) || reply->status != 200 ||
      !SameScope(*reply->payload, *args.FindDict("scope"))) {
    return std::nullopt;
  }
  const auto* task_id = args.FindString("task_id");
  if (!AdmitReceipt(reply->payload->Find("receipt"), *args.FindDict("scope"),
                    args.FindString("request_id"), task_id)) {
    return std::nullopt;
  }
  return TaskUrl(*task_id);
}

GURL TaskUrl(std::string_view task_id) {
  return GURL(
      base::StrCat({"magican://work?view=tasks&selected=", task_id}));
}

}  // namespace magican::welcome::first_drop
