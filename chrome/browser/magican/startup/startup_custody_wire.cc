// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/startup_custody.h"

#include <algorithm>
#include <utility>

#include "base/json/json_reader.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/common/magican_ui_origin.h"

namespace magican::startup {
namespace {

void Wipe(std::string& secret) {
  std::ranges::fill(secret, '\0');
}

std::string EngineBinding(const GURL& engine) {
  auto parsed = credential::ParseApiOrigin(engine.spec());
  if (!parsed || !chrome::IsValidMagicanUiOrigin(engine)) {
    return {};
  }
  return credential::CanonicalEngineOrigin(*parsed);
}

bool ValidBearer(std::string_view bearer) {
  return bearer.size() == 47 && bearer.starts_with("mag_") &&
         std::ranges::all_of(bearer.substr(4), [](char c) {
           return base::IsAsciiAlpha(c) || base::IsAsciiDigit(c) || c == '-' ||
                  c == '_';
         });
}

std::optional<credential::InboundHttp> SendSessionRequest(
    const CustodySession& session,
    std::string_view method,
    std::string_view path,
    credential::FetchTransport& transport) {
  const std::string origin = EngineBinding(session.engine());
  if (origin.empty() || !ValidBearer(session.bearer())) {
    return std::nullopt;
  }
  credential::OutboundHttp request;
  request.method = method;
  request.url = base::StrCat({origin, "/api/magician/v2/auth/", path});
  request.headers.emplace_back("authorization",
                               base::StrCat({"Bearer ", session.bearer()}));
  auto reply = transport.Send(request);
  Wipe(request.headers.front().second);
  if (!reply || reply->status != 200) {
    return std::nullopt;
  }
  return std::move(*reply);
}

std::optional<base::DictValue> ReadSession(
    const CustodySession& session,
    credential::FetchTransport& transport) {
  if (session.expiry() <= base::Time::Now()) {
    return std::nullopt;
  }
  const auto reply = SendSessionRequest(session, "GET", "session", transport);
  return reply ? base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC)
               : std::nullopt;
}

std::optional<Scope> ReadScope(const base::DictValue& json) {
  const auto* principal = json.FindString("principal");
  const auto* workspace = json.FindString("workspace");
  if (!principal || !workspace) {
    return std::nullopt;
  }
  Scope scope{*principal, *workspace};
  return IsValidScope(scope) ? std::optional(std::move(scope)) : std::nullopt;
}

}  // namespace

CustodySession::CustodySession(GURL engine,
                               base::Uuid record,
                               base::Time expiry,
                               std::string bearer)
    : engine_(std::move(engine)),
      record_(record),
      expiry_(expiry),
      bearer_(std::move(bearer)) {
  Wipe(bearer);
}

CustodySession::CustodySession(CustodySession&& other) noexcept
    : CustodySession(std::move(other.engine_),
                     other.record_,
                     other.expiry_,
                     std::move(other.bearer_)) {
  Wipe(other.bearer_);
}

CustodySession::~CustodySession() {
  Wipe(bearer_);
}

std::optional<CustodySession> ParseCustodyLogin(const GURL& engine,
                                                std::string_view body,
                                                Scope* scope) {
  if (!scope || EngineBinding(engine).empty() || body.size() > 8 * 1024) {
    return std::nullopt;
  }
  auto json = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  auto* token = json ? json->FindString("token") : nullptr;
  const auto* type = json ? json->FindString("token_type") : nullptr;
  const auto* expires = json ? json->FindString("expires_at") : nullptr;
  const auto* principal = json ? json->FindString("principal") : nullptr;
  const auto* workspace = json ? json->FindString("workspace") : nullptr;
  base::Time expiry;
  if (!token || !ValidBearer(*token) || !type || *type != "Bearer" ||
      !expires || !base::Time::FromUTCString(expires->c_str(), &expiry) ||
      expiry <= base::Time::Now() || !principal || !workspace ||
      !IsValidScope(Scope{*principal, *workspace})) {
    if (token) {
      Wipe(*token);
    }
    return std::nullopt;
  }
  *scope = {*principal, *workspace};
  return CustodySession(engine, base::Uuid::GenerateRandomV4(), expiry,
                        std::move(*token));
}

std::optional<Scope> VerifyCustodySession(
    const CustodySession& session,
    credential::FetchTransport& transport) {
  auto json = ReadSession(session, transport);
  return json ? ReadScope(*json) : std::nullopt;
}

bool VerifyCustodyWorkspaceBinding(const CustodySession& session,
                                   credential::FetchTransport& transport,
                                   const Scope& expected,
                                   std::string_view sign_in_set,
                                   std::string_view generation) {
  const auto json = ReadSession(session, transport);
  const auto* rows = json ? json->FindList("workspaces") : nullptr;
  if (!rows || ReadScope(*json) != expected) {
    return false;
  }
  const base::DictValue* bound = nullptr;
  for (const auto& entry : *rows) {
    const auto* row = entry.GetIfDict();
    const auto* id = row ? row->FindString("id") : nullptr;
    if (id && *id == expected.workspace) {
      if (bound) {
        return false;
      }
      bound = row;
    }
  }
  const auto* set = bound ? bound->FindString("sign_in_set") : nullptr;
  const auto* version = bound ? bound->FindString("generation") : nullptr;
  return set && *set == sign_in_set && version && *version == generation;
}

void LogoutCustodySession(const CustodySession& session,
                          credential::FetchTransport& transport) {
  SendSessionRequest(session, "POST", "logout", transport);
}

}  // namespace magican::startup
