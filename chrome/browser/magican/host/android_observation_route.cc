// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/android_observation_route.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "base/json/json_writer.h"
#include "base/no_destructor.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "base/values.h"
#include "chrome/common/magican_ui_origin.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::host {
namespace {

constexpr std::string_view kRoute = "/host/ui/android-observation";

struct OpenerSlot {
  base::Lock lock;
  AndroidObservationOpener opener GUARDED_BY(lock);
};

OpenerSlot& Slot() {
  static base::NoDestructor<OpenerSlot> slot;
  return *slot;
}

bool OpenRegisteredApproval(std::string_view trust_mode) {
  AndroidObservationOpener opener;
  {
    OpenerSlot& slot = Slot();
    base::AutoLock guard(slot.lock);
    opener = slot.opener;
  }
  return opener && opener.Run(trust_mode);
}

std::string_view HeadOf(std::string_view frame) {
  return frame.substr(0, frame.find("\r\n\r\n"));
}

std::string_view BodyOf(std::string_view frame) {
  const size_t end = frame.find("\r\n\r\n");
  return end == std::string_view::npos ? std::string_view()
                                       : frame.substr(end + 4);
}

// The query exactly as Desktop reads it: everything after the first `?` must
// be `trust=` and one reviewed mode.
std::optional<std::string_view> ReviewedTrustMode(std::string_view head) {
  const std::string_view request_line = head.substr(0, head.find("\r\n"));
  const std::vector<std::string_view> parts = base::SplitStringPiece(
      request_line, " ", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL);
  if (parts.size() != 3) {
    return std::nullopt;
  }
  const size_t question = parts[1].find('?');
  if (question == std::string_view::npos) {
    return std::nullopt;
  }
  std::string_view query = parts[1].substr(question + 1);
  if (!query.starts_with("trust=")) {
    return std::nullopt;
  }
  query.remove_prefix(std::char_traits<char>::length("trust="));
  if (query == kPlayIntegrityTrust || query == kOwnerPinnedTrust) {
    return query;
  }
  return std::nullopt;
}

std::optional<std::string_view> SingleOrigin(std::string_view head) {
  std::optional<std::string_view> origin;
  const std::vector<std::string_view> lines = base::SplitStringPieceUsingSubstr(
      head, "\r\n", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL);
  for (size_t i = 1; i < lines.size(); ++i) {
    const size_t colon = lines[i].find(':');
    if (colon == std::string_view::npos) {
      return std::nullopt;
    }
    if (!base::EqualsCaseInsensitiveASCII(
            base::TrimWhitespaceASCII(lines[i].substr(0, colon),
                                      base::TRIM_ALL),
            "origin")) {
      continue;
    }
    if (origin) {
      return std::nullopt;
    }
    origin =
        base::TrimWhitespaceASCII(lines[i].substr(colon + 1), base::TRIM_ALL);
  }
  return origin;
}

RouteReply JsonReply(int status,
                     std::string_view reason,
                     base::DictValue body,
                     std::optional<std::string> allow_origin) {
  RouteReply reply;
  reply.status = status;
  reply.reason = std::string(reason);
  reply.body = base::WriteJson(body).value_or("{}");
  reply.allow_origin = std::move(allow_origin);
  return reply;
}

}  // namespace

std::optional<std::string> TrustedLocalSettingsOrigin(
    std::string_view head,
    const settings::RouteSettings& settings) {
  const auto origin = SingleOrigin(head);
  // The value is echoed in a response header: printable ASCII only.
  if (!origin || origin->empty() ||
      !std::ranges::all_of(
          *origin, [](unsigned char c) { return c > ' ' && c < 0x7f; })) {
    return std::nullopt;
  }
  if (*origin == chrome::kPackagedMagicanUiOrigin) {
    return std::string(*origin);
  }
  const GURL url(*origin);
  if (!url.is_valid() || !url.SchemeIs("http") || url.has_username() ||
      url.has_password() || url.path() != "/" || url.has_query() ||
      url.has_ref()) {
    return std::nullopt;
  }
  const std::string_view host = url.HostNoBracketsPiece();
  if (host != "localhost" && host != "127.0.0.1" && host != "::1") {
    return std::nullopt;
  }
  const int port = url.EffectiveIntPort();
  const GURL ui_url = chrome::GetMagicanUiOrigin();
  const auto caller_origin = url::Origin::Create(url);
  if (caller_origin.Serialize() != *origin) {
    return std::nullopt;
  }
  const bool preview = chrome::IsValidMagicanUiOrigin(ui_url) &&
                       url::Origin::Create(ui_url) == caller_origin;
  if (port <= 0 || (port != settings.magician_port && !preview)) {
    return std::nullopt;
  }
  return std::string(*origin);
}

void SetAndroidObservationOpener(AndroidObservationOpener opener) {
  AndroidObservationOpener replaced;
  OpenerSlot& slot = Slot();
  {
    base::AutoLock guard(slot.lock);
    replaced = std::move(slot.opener);
    slot.opener = std::move(opener);
  }
  // Drop the previous callback outside the lock. Its destructor may
  // re-enter this function.
  replaced.Reset();
}

std::optional<RouteReply> ReplyForAndroidObservation(
    std::string_view method,
    std::string_view path,
    std::string_view frame,
    const settings::RouteSettings& settings) {
  if (method != "POST" || path != kRoute) {
    return std::nullopt;
  }
  const std::string_view head = HeadOf(frame);
  auto origin = TrustedLocalSettingsOrigin(head, settings);
  if (!origin) {
    return JsonReply(
        403, "Forbidden",
        base::DictValue()
            .Set("ok", false)
            .Set("error",
                 "Android observation setup requires the configured "
                 "local Web Settings origin"),
        std::nullopt);
  }
  const auto trust_mode = ReviewedTrustMode(head);
  if (!trust_mode || !BodyOf(frame).empty()) {
    return JsonReply(
        400, "Bad Request",
        base::DictValue()
            .Set("opened", false)
            .Set("error",
                 "request must contain one reviewed trust mode and an "
                 "empty body"),
        std::move(origin));
  }
  if (!OpenRegisteredApproval(*trust_mode)) {
    return JsonReply(503, "Service Unavailable",
                     base::DictValue()
                         .Set("opened", false)
                         .Set("error", "Magican cannot show the approval now"),
                     std::move(origin));
  }
  return JsonReply(200, "OK", base::DictValue().Set("opened", true),
                   std::move(origin));
}

}  // namespace magican::host
