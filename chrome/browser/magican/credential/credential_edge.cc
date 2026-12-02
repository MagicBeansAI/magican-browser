// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_edge.h"

#include <algorithm>
#include <string>
#include <utility>

#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "url/origin.h"

namespace magican::credential {
namespace {

constexpr size_t kMaxProfileBytes = 32 * 1024;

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
    std::string_view encoded) {
  if (!origin.is_valid() || encoded.size() > kMaxProfileBytes) {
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
    if (!KnownProfileKey(key)) {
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
  return fields;
}

// Translate the existing Keychain schema here. The wire schema for new
// reach credentials is separate from this storage compatibility path.
EdgeOuterHeaders TakeOuterHeaders(base::DictValue& fields) {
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

}  // namespace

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

std::optional<EdgeProfileForTransport> DecodeEdgeProfileForTransport(
    const GURL& origin,
    std::string_view encoded) {
  auto fields = IsCanonicalHttps(origin)
                    ? ValidatedProfileFields(origin, encoded)
                    : std::nullopt;
  if (!fields) {
    return std::nullopt;
  }
  return EdgeProfileForTransport{std::move(*fields->FindString("device_id")),
                                 std::move(*fields->FindString("workspace")),
                                 std::move(*fields->FindString("token")),
                                 TakeOuterHeaders(*fields)};
}

std::optional<EdgeOuterHeaders> DecodeEdgeOuterHeaders(
    const GURL& origin,
    std::string_view encoded) {
  auto fields = IsCanonicalHttps(origin)
                    ? ValidatedProfileFields(origin, encoded)
                    : std::nullopt;
  if (!fields) {
    return std::nullopt;
  }
  std::ranges::fill(base::span(*fields->FindString("token")), '\0');
  return TakeOuterHeaders(*fields);
}

}  // namespace magican::credential
