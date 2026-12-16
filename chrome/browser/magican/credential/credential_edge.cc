// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_edge.h"

#include <algorithm>
#include <set>
#include <string>
#include <utility>

#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "crypto/hmac.h"
#include "net/base/url_util.h"
#include "net/http/http_util.h"
#include "url/origin.h"

namespace magican::credential {
namespace {

constexpr size_t kMaxProfileBytes = 32 * 1024;
constexpr std::string_view kGatewayKey = "outer_gateway_headers";

bool ValidHeaderValue(const std::string* value, size_t max_length) {
  if (!value || value->empty() || value->size() > max_length) {
    return false;
  }
  // Same check as net::HttpUtil::IsValidHeaderValue: no NUL, CR, or LF.
  return value->find('\0') == std::string::npos &&
         value->find('\r') == std::string::npos &&
         value->find('\n') == std::string::npos;
}

bool KnownProfileKey(std::string_view key) {
  return key == "schema_version" || key == "origin" || key == "device_id" ||
         key == "label" || key == "principal" || key == "workspace" ||
         key == "token" || key == "cloudflare_access";
}

bool KnownAccessKey(std::string_view key) {
  return key == "client_id" || key == "client_secret";
}

std::optional<base::DictValue> ValidatedProfileFields(
    const GURL& origin,
    std::string_view encoded,
    bool allow_gateway = false) {
  const size_t limit =
      kMaxProfileBytes + (allow_gateway ? kMaxEdgeGatewayEncodedBytes + 64 : 0);
  if (!origin.is_valid() || encoded.size() > limit) {
    return std::nullopt;
  }
  const std::optional<ApiOrigin> parsed = ParseApiOrigin(origin.spec());
  if (!parsed) {
    return std::nullopt;
  }
  std::optional<base::DictValue> fields =
      base::JSONReader::ReadDict(encoded, base::JSON_PARSE_RFC);
  if (!fields || fields->FindInt("schema_version") != 1) {
    return std::nullopt;
  }
  for (const auto [key, value] : *fields) {
    (void)value;
    if (!KnownProfileKey(key) && !(allow_gateway && key == kGatewayKey)) {
      return std::nullopt;
    }
  }
  const std::string* stored_origin = fields->FindString("origin");
  const std::string* device = fields->FindString("device_id");
  const std::string* workspace = fields->FindString("workspace");
  const std::string* bearer = fields->FindString("token");
  const std::string* principal = fields->FindString("principal");
  const std::string* label = fields->FindString("label");
  if (!stored_origin ||
      *stored_origin != url::Origin::Create(origin).Serialize() ||
      !ValidHeaderValue(device, 160) || !workspace || workspace->empty() ||
      workspace->size() > 160 || !ValidHeaderValue(bearer, 4096) ||
      !principal || principal->empty() || !label || label->empty()) {
    return std::nullopt;
  }
  if (const base::Value* outer = fields->Find("cloudflare_access");
      outer && !outer->is_none()) {
    const base::DictValue* access = outer->GetIfDict();
    if (!access) {
      return std::nullopt;
    }
    for (const auto [key, value] : *access) {
      (void)value;
      if (!KnownAccessKey(key)) {
        return std::nullopt;
      }
    }
    const std::string* id = access->FindString("client_id");
    const std::string* secret = access->FindString("client_secret");
    if (!ValidHeaderValue(id, 4096) || !ValidHeaderValue(secret, 4096)) {
      return std::nullopt;
    }
  }
  if (const auto* gateway = fields->Find(kGatewayKey)) {
    const auto* object = gateway->GetIfDict();
    if (!object || !DecodeEdgeGateway(origin, *object)) {
      return std::nullopt;
    }
  }
  return fields;
}

// Translate the existing Keychain schema here. The wire schema for new
// reach credentials is separate from this storage compatibility path.
EdgeOuterHeaders TakeOuterHeaders(const GURL& origin, base::DictValue& fields) {
  if (const auto* gateway = fields.FindDict(kGatewayKey)) {
    // ValidatedProfileFields has already admitted the complete object.
    return std::move(*DecodeEdgeGateway(origin, *gateway));
  }
  EdgeOuterHeaders result;
  if (auto* access = fields.FindDict("cloudflare_access")) {
    result.emplace_back("cf-access-client-id",
                        std::move(*access->FindString("client_id")));
    result.emplace_back("cf-access-client-secret",
                        std::move(*access->FindString("client_secret")));
  }
  return result;
}

bool IsCanonicalHttps(const GURL& origin) {
  return origin.SchemeIs("https") &&
         origin == url::Origin::Create(origin).GetURL();
}

bool IsReservedOuterHeader(std::string_view lower_name) {
  constexpr std::string_view kReserved[] = {
      "authorization",
      "proxy-authorization",
      "proxy-authenticate",
      "www-authenticate",
      "cookie",
      "set-cookie",
      "host",
      "origin",
      "referer",
      "connection",
      "transfer-encoding",
      "te",
      "trailer",
      "upgrade",
      "keep-alive",
      "forwarded",
      "via",
      "x-real-ip",
      "cf-connecting-ip",
      "cf-access-jwt-assertion",
      "x-magdroid-device",
      "true-client-ip",
      "x-principal",
      "x-workspace",
  };
  return std::ranges::contains(kReserved, lower_name) ||
         lower_name.starts_with("x-magician-") ||
         lower_name.starts_with("x-forwarded-") ||
         lower_name.starts_with("sec-") || lower_name.starts_with("content-");
}

}  // namespace

bool ValidEdgeOuterHeaders(const EdgeOuterHeaders& headers) {
  if (headers.size() > 8) {
    return false;
  }
  size_t bytes = 0;
  std::set<std::string> names;
  for (const auto& [name, value] : headers) {
    if (name.empty() || name.size() > 128 ||
        !net::HttpUtil::IsValidHeaderName(name) ||
        !ValidHeaderValue(&value, 4096)) {
      return false;
    }
    auto lower = base::ToLowerASCII(name);
    if (IsReservedOuterHeader(lower) ||
        !names.insert(std::move(lower)).second) {
      return false;
    }
    bytes += name.size() + value.size();
  }
  return bytes <= 16 * 1024;
}

std::optional<EdgeOuterHeaders> DecodeEdgeGateway(
    const GURL& origin,
    const base::DictValue& fields) {
  if (!IsCanonicalHttps(origin) || net::IsLocalhost(origin) ||
      fields.size() != 3) {
    return std::nullopt;
  }
  const auto* bound = fields.FindString("origin");
  const auto* revision = fields.FindString("revision");
  const auto* headers = fields.FindList("headers");
  if (!bound || *bound != url::Origin::Create(origin).Serialize() ||
      !revision || revision->empty() || revision->size() > 128 ||
      !std::ranges::all_of(*revision,
                           [](char ch) {
                             return base::IsAsciiAlphaNumeric(ch) ||
                                    ch == '-' || ch == '_' || ch == '.';
                           }) ||
      !headers || headers->size() > 8) {
    return std::nullopt;
  }
  EdgeOuterHeaders result;
  for (const auto& entry : *headers) {
    const auto* header = entry.GetIfDict();
    if (!header || header->size() != 2) {
      return std::nullopt;
    }
    const auto* name = header->FindString("name");
    const auto* value = header->FindString("value");
    if (!name || name->size() > 128 || !value || value->size() > 4096) {
      return std::nullopt;
    }
    result.emplace_back(*name, *value);
  }
  return ValidEdgeOuterHeaders(result) ? std::make_optional(std::move(result))
                                       : std::nullopt;
}

std::optional<EdgeProfileStorage> SplitEdgeProfileForStorage(
    const GURL& origin,
    std::string_view encoded) {
  auto fields = ValidatedProfileFields(origin, encoded, /*allow_gateway=*/true);
  if (!fields) {
    return std::nullopt;
  }
  std::optional<std::string> gateway;
  if (const auto* object = fields->FindDict(kGatewayKey)) {
    gateway = base::WriteJson(*object);
    if (!gateway || gateway->size() > kMaxEdgeGatewayEncodedBytes) {
      return std::nullopt;
    }
    fields->Remove(kGatewayKey);
  }
  auto key_context =
      base::WriteJson(base::DictValue()
                          .Set("domain", "magican:edge:gateway-account:v1")
                          .Set("origin", origin.spec())
                          .Set("device_id", *fields->FindString("device_id"))
                          .Set("workspace", *fields->FindString("workspace")));
  auto legacy = base::WriteJson(*fields);
  if (!key_context || !legacy || legacy->size() > kMaxProfileBytes) {
    return std::nullopt;
  }
  auto* bearer = fields->FindString("token");
  auto account = base::HexEncodeLower(crypto::hmac::SignSha256(
      base::as_byte_span(*bearer), base::as_byte_span(*key_context)));
  std::ranges::fill(base::span(*bearer), '\0');
  return EdgeProfileStorage{std::move(*legacy), std::move(account),
                            std::move(gateway)};
}

std::optional<std::string> ComposeEdgeProfileForTransport(
    const GURL& origin,
    std::string_view legacy,
    std::string_view gateway) {
  auto fields = ValidatedProfileFields(origin, legacy);
  if (!fields || gateway.size() > kMaxEdgeGatewayEncodedBytes) {
    return std::nullopt;
  }
  auto object = base::JSONReader::ReadDict(gateway, base::JSON_PARSE_RFC);
  if (!object || !DecodeEdgeGateway(origin, *object)) {
    return std::nullopt;
  }
  fields->Set(kGatewayKey, std::move(*object));
  return base::WriteJson(*fields);
}

std::optional<std::string> AcceptedEdgeProfile(const GURL& origin,
                                               std::string_view encoded) {
  return ValidatedProfileFields(origin, encoded)
             ? std::make_optional<std::string>(encoded)
             : std::nullopt;
}

std::optional<std::string> EdgeProfileDeviceId(const GURL& origin,
                                               std::string_view encoded) {
  auto fields = ValidatedProfileFields(origin, encoded);
  if (!fields) {
    return std::nullopt;
  }
  const std::string* device = fields->FindString("device_id");
  if (!device) {
    return std::nullopt;
  }
  return *device;
}

std::optional<std::pair<std::string, std::string>> EdgeProfileScope(
    const GURL& origin, std::string_view encoded) {
  auto fields = ValidatedProfileFields(origin, encoded, /*allow_gateway=*/true);
  if (!fields)
    return std::nullopt;
  return std::make_pair(*fields->FindString("principal"),
                        *fields->FindString("workspace"));
}

std::optional<EdgeProfileForTransport> DecodeEdgeProfileForTransport(
    const GURL& origin,
    std::string_view encoded) {
  auto fields =
      IsCanonicalHttps(origin)
          ? ValidatedProfileFields(origin, encoded, /*allow_gateway=*/true)
          : std::nullopt;
  if (!fields) {
    return std::nullopt;
  }
  return EdgeProfileForTransport{std::move(*fields->FindString("device_id")),
                                 std::move(*fields->FindString("workspace")),
                                 std::move(*fields->FindString("token")),
                                 TakeOuterHeaders(origin, *fields),
                                 std::move(*fields->FindString("principal"))};
}

std::optional<EdgeOuterHeaders> DecodeEdgeOuterHeaders(
    const GURL& origin,
    std::string_view encoded) {
  auto fields =
      IsCanonicalHttps(origin)
          ? ValidatedProfileFields(origin, encoded, /*allow_gateway=*/true)
          : std::nullopt;
  if (!fields) {
    return std::nullopt;
  }
  std::ranges::fill(base::span(*fields->FindString("token")), '\0');
  auto headers = TakeOuterHeaders(origin, *fields);
  return ValidEdgeOuterHeaders(headers) ? std::make_optional(std::move(headers))
                                        : std::nullopt;
}

}  // namespace magican::credential
