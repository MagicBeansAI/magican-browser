// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/preview_channel.h"

#include <algorithm>
#include <charconv>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/values.h"

namespace magican::live_automation {
namespace {

constexpr size_t kMaxBytes = 1024;

bool ValidSession(std::string_view session) {
  return session.size() == 32 &&
         session.find_first_not_of("0123456789abcdef") == std::string_view::npos &&
         session.find_first_not_of('0') != std::string_view::npos;
}

uint64_t Number(const base::DictValue& body, std::string_view key) {
  const auto* s = body.FindString(key);
  if (!s || s->empty() || s->front() == '0') {
    return 0;
  }
  uint64_t value = 0;
  const auto* end = s->data() + s->size();
  auto parsed = std::from_chars(s->data(), end, value);
  return parsed.ec == std::errc{} && parsed.ptr == end ? value : 0;
}

}  // namespace

PreviewChannel::PreviewChannel(Scope owner,
                               uint64_t report_id,
                               TimePoint deadline,
                               std::string_view negotiated,
                               std::string_view session)
    : owner_(owner), preview_(owner, report_id, deadline) {
  if (negotiated != "liveBrowserPreview.v1" || !ValidSession(session) ||
      !owner.owner.attempt_id || !owner.owner.owner_epoch || !report_id ||
      !owner.connection || !owner.instruction_revision || !owner.policy_revision ||
      !owner.tab || !owner.primary_frame || !owner.document_epoch ||
      !owner.route_revision) {
    preview_.Stop();
    return;
  }
  session_ = session;
}

std::optional<std::string> PreviewChannel::Next(Scope current,
                                                Scope recipient,
                                                TimePoint now) {
  preview_.OnTimer(current, now);
  if (recipient != owner_ || session_.empty()) {
    return std::nullopt;
  }
  base::DictValue body;
  body.Set("session", session_);
  base::DictValue envelope;
  if (auto id = preview_.Cancellation(current, now)) {
    if (cancelled_ == *id) {
      return std::nullopt;
    }
    cancelled_ = *id;
    body.Set("request", std::to_string(*id));
    envelope.Set("cancel", std::move(body));
  } else if (auto choice = preview_.Select(current, now)) {
    body.Set("request", std::to_string(choice->request_id));
    body.Set("revision", std::to_string(choice->revision));
    body.Set("handle", std::to_string(choice->handle));
    body.Set("step", choice->step == Step::kEdit ? "edit" : "activate");
    envelope.Set("select", std::move(body));
  } else {
    return std::nullopt;
  }
  auto bytes = base::WriteJson(envelope);
  if (!bytes || bytes->size() > kMaxBytes) {
    preview_.Stop();
    return std::nullopt;
  }
  return bytes;
}

PreviewChannel::Result PreviewChannel::Malformed() {
  session_.clear();
  preview_.Stop();
  return Result::kDeclined;
}

PreviewChannel::Result PreviewChannel::Receive(Scope current,
                                               Scope sender,
                                               TimePoint now,
                                               std::string_view bytes) {
  preview_.OnTimer(current, now);
  if (current != owner_ || sender != owner_ || session_.empty()) {
    return Result::kIgnored;
  }
  if (bytes.size() > kMaxBytes || bytes.starts_with("\xef\xbb\xbf")) {
    return Malformed();
  }
  auto root = base::JSONReader::ReadDict(bytes, base::JSON_PARSE_RFC, 4);
  if (!root || root->size() != 1) {
    return Malformed();
  }
  const auto* body = root->FindDict("matched");
  const bool matched = body != nullptr;
  if (!body) {
    body = root->FindDict("declined");
  }
  if (!body) {
    body = root->FindDict("cancelled");
  }
  // JSONReader collapses duplicate keys. All legal fields are scalar ASCII
  // strings without colons, so every extra separator is invalid.
  const int fields = matched ? 5 : 2;
  if (!body || body->size() != static_cast<size_t>(fields) ||
      std::count(bytes.begin(), bytes.end(), ':') != fields + 1) {
    return Malformed();
  }
  const auto* session = body->FindString("session");
  const auto id = Number(*body, "request");
  if (!session || !ValidSession(*session) || !id) {
    return Malformed();
  }
  if (*session != session_) {
    return Result::kIgnored;
  }
  std::optional<DecisionPreview::Choice> choice;
  if (matched) {
    const auto revision = Number(*body, "revision");
    const auto handle = Number(*body, "handle");
    const auto* step = body->FindString("step");
    if (!revision || !handle || !step ||
        (*step != "edit" && *step != "activate")) {
      return Malformed();
    }
    choice = DecisionPreview::Choice{id, revision, handle,
                                     *step == "edit" ? Step::kEdit
                                                     : Step::kActivate};
  }
  return preview_.OnReply(current, sender, id, choice, now);
}

}  // namespace magican::live_automation
