// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_plan_bridge.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

#include "base/strings/string_util.h"

namespace magican::welcome::plan_bridge {
namespace {

bool IsId(const base::Value* value) {
  return value && value->is_string() && !value->GetString().empty() &&
         value->GetString().size() <= kMaxIdBytes &&
         std::ranges::all_of(value->GetString(), [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_';
         });
}

bool IsOneOf(const base::Value* value,
             std::initializer_list<std::string_view> choices) {
  return value && value->is_string() &&
         std::ranges::find(choices, value->GetString()) != choices.end();
}

// A non-negative whole number a JS number carries exactly (u64 revision).
std::optional<double> Whole(const base::Value* value) {
  if (!value) {
    return std::nullopt;
  }
  if (value->is_int()) {
    return value->GetInt() >= 0 ? std::optional<double>(value->GetInt())
                                : std::nullopt;
  }
  constexpr double kMaxExactJsInteger = 9007199254740991.0;
  if (value->is_double() && value->GetDouble() >= 0 &&
      value->GetDouble() <= kMaxExactJsInteger &&
      std::trunc(value->GetDouble()) == value->GetDouble()) {
    return value->GetDouble();
  }
  return std::nullopt;
}

// The fields every plan operation carries: the engine, a current setup id
// and the revision the page saw.
bool HasScope(const base::DictValue& args) {
  return IsId(args.Find("engine_id")) && IsId(args.Find("setup_id")) &&
         Whole(args.Find("expected_revision")).has_value();
}

}  // namespace

bool IsOperation(std::string_view operation) {
  return operation == kUpdatePlanPiece || operation == kRequestPlanReset ||
         operation == kConfirmPlanReset;
}

bool IsValidRequest(std::string_view operation, const base::DictValue& args) {
  if (!HasScope(args)) {
    return false;
  }
  if (operation == kUpdatePlanPiece) {
    // model.rs `PlanPieceInput`: piece, state and an optional source. The
    // engine decides whether the combination is editable.
    const auto* source = args.Find("source");
    return args.size() == (source ? 7u : 6u) &&
           IsId(args.Find("idempotency_key")) &&
           IsOneOf(args.Find("piece"), {"ai", "memory", "local", "reach"}) &&
           IsOneOf(args.Find("state"), {"on", "off", "plus"}) &&
           (!source ||
            IsOneOf(source, {"credits", "local", "byok", "linked", "magican",
                             "plus", "own", "off"}));
  }
  if (operation == kRequestPlanReset) {
    // model.rs `PlanResetRequestInput`: no idempotency key, no token.
    return args.size() == 3;
  }
  if (operation == kConfirmPlanReset) {
    // model.rs `PlanResetConfirmInput`: the token staged by the request.
    return args.size() == 5 && IsId(args.Find("idempotency_key")) &&
           IsId(args.Find("token"));
  }
  return false;
}

std::string_view Path(std::string_view operation) {
  if (operation == kUpdatePlanPiece) {
    return "/plans/pieces";
  }
  if (operation == kRequestPlanReset) {
    return "/plans/reset/request";
  }
  if (operation == kConfirmPlanReset) {
    return "/plans/reset/confirm";
  }
  return {};
}

std::optional<base::DictValue> AdmitResetConfirmation(
    const base::DictValue* payload,
    const base::DictValue& args) {
  const auto* confirmation =
      payload ? payload->FindDict("reset_confirmation") : nullptr;
  if (!confirmation || payload->size() != 1 || confirmation->size() != 4) {
    return std::nullopt;
  }
  const auto* requested = args.FindString("setup_id");
  const auto expected = Whole(args.Find("expected_revision"));
  const auto* setup_id = confirmation->FindString("setup_id");
  const auto revision = Whole(confirmation->Find("revision"));
  if (!requested || !expected || !IsId(confirmation->Find("token")) ||
      !setup_id || *setup_id != *requested || revision != expected ||
      !Whole(confirmation->Find("expires_at"))) {
    return std::nullopt;
  }
  return base::DictValue().Set("reset_confirmation", confirmation->Clone());
}

}  // namespace magican::welcome::plan_bridge
