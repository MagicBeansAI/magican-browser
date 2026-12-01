// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/whatsapp_ring.h"

#include "base/containers/fixed_flat_set.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"

namespace magican::signals {

namespace {

constexpr auto kRingDecisions = base::MakeFixedFlatSet<std::string_view>({
    "incoming",
    "ongoing",
    "approved",
    "join",
    "listen",
    "ignored",
    "cleared",
    "cancel",
    "ended",
    "profile",
});

// `.replace(/\s+/g, ' ').trim().slice(0, 180)` (ring.mjs:63-69). JavaScript
// slices UTF-16 units, so this does too.
std::string CapText(const std::string* text) {
  if (!text) {
    return std::string();
  }
  std::u16string flat =
      base::CollapseWhitespace(base::UTF8ToUTF16(*text), false);
  if (flat.size() > kRingTextLimit) {
    flat.resize(kRingTextLimit);
  }
  return base::UTF16ToUTF8(flat);
}

}  // namespace

RingMessage::RingMessage() = default;
RingMessage::RingMessage(const RingMessage&) = default;
RingMessage& RingMessage::operator=(const RingMessage&) = default;
RingMessage::~RingMessage() = default;

RingPlan::RingPlan() = default;
RingPlan::RingPlan(const RingPlan&) = default;
RingPlan& RingPlan::operator=(const RingPlan&) = default;
RingPlan::~RingPlan() = default;

bool IsRingDecision(std::string_view decision) {
  return kRingDecisions.contains(decision);
}

bool IsAttendanceDecision(std::string_view decision) {
  return decision == "join" || decision == "approved" || decision == "listen";
}

std::optional<RingMessage> RingMessageFromPage(const base::DictValue& report) {
  const std::string* decision = report.FindString("decision");
  if (!decision || !IsRingDecision(*decision)) {
    return std::nullopt;
  }
  // The script counts from 1; anything else (missing, fractional, or a
  // number V8 sent as a double) names no call.
  const std::optional<int> occurrence = report.FindInt("occurrence");
  if (!occurrence || *occurrence < 1) {
    return std::nullopt;
  }
  RingMessage message;
  message.decision = *decision;
  message.occurrence = *occurrence;
  const std::string* url = report.FindString("url");
  if (url && (base::StartsWith(*url, kWhatsAppDefaultUrl) ||
              *url == kWhatsAppOrigin)) {
    message.url = *url;
  }
  message.title = CapText(report.FindString("title"));
  message.caller = CapText(report.FindString("caller"));
  const std::string* surface = report.FindString("surface");
  if (surface && *surface == "ongoing") {
    message.surface = *surface;
  }
  return message;
}

base::DictValue RingEventParams(const RingMessage& message,
                                std::string_view request_id,
                                std::string_view call_id,
                                RingSource source) {
  base::DictValue params;
  params.Set("requestId", request_id);
  params.Set("callId", call_id);
  params.Set("source", source == RingSource::kChoice ? "choice" : "page");
  params.Set("decision", message.decision);
  // whatsAppRingPayload: anything but WhatsApp Web's own URL becomes its
  // root.
  const bool whatsapp_url =
      base::StartsWith(message.url, kWhatsAppDefaultUrl) ||
      message.url == kWhatsAppOrigin;
  params.Set("url", whatsapp_url ? message.url : kWhatsAppDefaultUrl);
  params.Set("title", CapText(&message.title));
  if (std::string caller = CapText(&message.caller); !caller.empty()) {
    params.Set("caller", std::move(caller));
  }
  if (IsAttendanceDecision(message.decision) &&
      message.surface == "ongoing") {
    params.Set("surface", "ongoing");
  }
  return params;
}

RingPlan PlanRingApply(const std::optional<std::string>& applied,
                       std::string_view phase) {
  RingPlan plan;
  const std::string applied_value = applied.value_or(std::string());
  if (phase == "approved" || phase == "listening") {
    const std::string verb = phase == "listening" ? "listen" : "join";
    const bool already =
        (applied && applied_value == verb) ||
        (phase == "approved" &&
         (applied_value == "approved" || applied_value == "join"));
    plan.applied = verb;
    if (already) {
      plan.keep_polling = false;
      return plan;
    }
    plan.apply = verb == "listen" ? RingApply::kListen : RingApply::kJoin;
    plan.keep_polling = true;
    return plan;
  }
  if (phase == "leaving") {
    plan.applied = "leave";
    if (applied_value != "leave") {
      plan.apply = RingApply::kLeave;
    }
    plan.keep_polling = true;
    return plan;
  }
  if (phase == "cancelled") {
    plan.applied = "cancel";
    if (applied_value != "cancel") {
      plan.apply = RingApply::kCancel;
    }
    plan.keep_polling = false;
    return plan;
  }
  if (phase == "ignored") {
    plan.applied = "ignored";
    if (applied_value != "ignored") {
      plan.apply = RingApply::kIgnore;
    }
    plan.keep_polling = false;
    return plan;
  }
  if (phase == "incoming" || phase == "ongoing") {
    plan.keep_polling = true;
    return plan;
  }
  return plan;
}

}  // namespace magican::signals
