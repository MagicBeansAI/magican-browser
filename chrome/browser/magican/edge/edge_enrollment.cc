// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_enrollment.h"

#include <algorithm>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_edge.h"
#include "net/base/url_util.h"
#include "url/origin.h"
#include "url/url_constants.h"

namespace magican::edge {
namespace {

bool IsTicketPart(std::string_view value, size_t max_size) {
  return !value.empty() && value.size() <= max_size &&
         std::ranges::all_of(
             value, [](unsigned char ch) { return ch > ' ' && ch < 0x7f; });
}

std::optional<GURL> EnrollmentQueryUrl(const GURL& link) {
  if (!link.is_valid() ||
      (!link.SchemeIs("magican") && !link.SchemeIs("magican-desktop")) ||
      link.spec().size() > 8192) {
    return std::nullopt;
  }
  // Parse as a standard URL even in tests or embedders that have not
  // registered both custom schemes. This URL is never navigated or fetched.
  const std::string_view tail =
      std::string_view(link.spec()).substr(link.scheme_piece().size() + 1);
  if (!tail.starts_with("//connect?") && !tail.starts_with("//connect/?")) {
    return std::nullopt;
  }
  GURL query(base::StrCat({"https:", tail}));
  if (!query.is_valid() || query.has_ref()) {
    return std::nullopt;
  }
  return query;
}

}  // namespace

EnrollmentTicket::EnrollmentTicket() = default;
EnrollmentTicket::EnrollmentTicket(EnrollmentTicket&&) = default;
EnrollmentTicket& EnrollmentTicket::operator=(EnrollmentTicket&&) = default;
EnrollmentTicket::~EnrollmentTicket() = default;

bool IsRemoteEdgeOrigin(const GURL& origin) {
  return origin.is_valid() && origin.SchemeIs(url::kHttpsScheme) &&
         origin == url::Origin::Create(origin).GetURL() &&
         !net::IsLocalhost(origin);
}

std::optional<EnrollmentTicket> ParseEnrollmentLink(const GURL& link) {
  const auto query = EnrollmentQueryUrl(link);
  if (!query) {
    return std::nullopt;
  }
  std::string kind;
  std::string origin;
  EnrollmentTicket ticket;
  for (net::QueryIterator parameter(*query); !parameter.IsAtEnd();
       parameter.Advance()) {
    std::string* destination = nullptr;
    const auto key = parameter.GetKey();
    if (key == "kind") {
      destination = &kind;
    } else if (key == "base") {
      destination = &origin;
    } else if (key == "id") {
      destination = &ticket.id;
    } else if (key == "secret") {
      destination = &ticket.secret;
    }
    if (!destination || !destination->empty() || parameter.GetValue().empty()) {
      return std::nullopt;
    }
    *destination = base::UnescapeBinaryURLComponent(parameter.GetValue());
  }
  ticket.origin = GURL(origin);
  if (kind != "desktop" || origin.find('\0') != std::string::npos ||
      !IsRemoteEdgeOrigin(ticket.origin) || !IsTicketPart(ticket.id, 256) ||
      !IsTicketPart(ticket.secret, 1024)) {
    return std::nullopt;
  }
  return ticket;
}

std::optional<std::string> EncodeEnrollmentExchange(
    const EnrollmentTicket& ticket,
    std::string_view device_id,
    std::string_view label) {
  base::DictValue request;
  request.Set("enrollment_id", ticket.id);
  request.Set("secret", ticket.secret);
  request.Set("device_id", device_id);
  request.Set("label", label);
  return base::WriteJson(request);
}

std::optional<std::string> DecodeEnrolledProfile(const GURL& origin,
                                                 std::string_view device_id,
                                                 std::string_view response) {
  auto body = base::JSONReader::ReadDict(response, base::JSON_PARSE_RFC);
  if (!body) {
    return std::nullopt;
  }
  const auto* kind = body->FindString("client_kind");
  const auto* device = body->FindString("device_id");
  if (!kind || *kind != "desktop" || !device || *device != device_id) {
    return std::nullopt;
  }
  base::DictValue profile;
  profile.Set("schema_version", 1);
  profile.Set("origin", url::Origin::Create(origin).Serialize());
  for (const char* field :
       {"device_id", "label", "principal", "workspace", "token"}) {
    const auto* value = body->FindString(field);
    if (!value || value->empty()) {
      return std::nullopt;
    }
    profile.Set(field, *value);
  }
  if (const auto* access = body->Find("cloudflare_access");
      access && !access->is_none()) {
    const auto* fields = access->GetIfDict();
    if (!fields || !fields->FindString("client_id") ||
        !fields->FindString("client_secret")) {
      return std::nullopt;
    }
    base::DictValue outer;
    outer.Set("client_id", *fields->FindString("client_id"));
    outer.Set("client_secret", *fields->FindString("client_secret"));
    profile.Set("cloudflare_access", std::move(outer));
  }
  if (const auto* gateway = body->Find("outer_gateway_headers")) {
    const auto* fields = gateway->GetIfDict();
    if (!fields || !credential::DecodeEdgeGateway(origin, *fields)) {
      return std::nullopt;
    }
    profile.Set("outer_gateway_headers", fields->Clone());
  }
  return base::WriteJson(profile);
}

}  // namespace magican::edge
