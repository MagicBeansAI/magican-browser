// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_PLAN_BRIDGE_H_
#define CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_PLAN_BRIDGE_H_

#include <optional>
#include <string_view>

#include "base/values.h"

// The packaged Welcome plan-piece and plan-reset operations
// (AU3.onboard.11). The renderer sends words, ids and revisions only. These
// helpers are pure: they check renderer payloads against the engine's input
// shapes (magician-api server_setup_api/model.rs `PlanPieceInput`,
// `PlanResetRequestInput`, `PlanResetConfirmInput`), name the engine route,
// and admit the reset request's confirmation reply.
//
// A whole-plan reset is the engine's two-step contract: `requestPlanReset`
// stages a one-use token bound to the current revision and changes nothing;
// only `confirmPlanReset` with that token resets the plan. There is no
// one-step reset operation.
namespace magican::welcome::plan_bridge {

inline constexpr std::string_view kUpdatePlanPiece = "updatePlanPiece";
inline constexpr std::string_view kRequestPlanReset = "requestPlanReset";
inline constexpr std::string_view kConfirmPlanReset = "confirmPlanReset";

// Engine ids, idempotency keys and reset tokens: `valid_id` in model.rs.
inline constexpr size_t kMaxIdBytes = 128;

bool IsOperation(std::string_view operation);
bool IsValidRequest(std::string_view operation, const base::DictValue& args);

// The route below `/api/magician/v2/server/setup`, or empty for any other
// operation.
std::string_view Path(std::string_view operation);

// The value the page may see from a `200` reset request:
// `{reset_confirmation: {token, setup_id, revision, expires_at}}` with exactly
// those engine fields, for the requested setup and revision. Anything else is
// nullopt.
std::optional<base::DictValue> AdmitResetConfirmation(
    const base::DictValue* payload,
    const base::DictValue& args);

}  // namespace magican::welcome::plan_bridge

#endif  // CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_PLAN_BRIDGE_H_
