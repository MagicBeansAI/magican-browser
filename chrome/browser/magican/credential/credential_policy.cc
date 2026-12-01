// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_policy.h"

#include <stdint.h>

#include "base/json/json_reader.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "url/gurl.h"

namespace magican::credential {

namespace {

constexpr char kInvalidSession[] = "The saved desktop session is invalid";
constexpr char kWrongSession[] =
    "The saved desktop session belongs to a different server";
constexpr char kInvalidToken[] = "The desktop session token is invalid";
constexpr char kInvalidSetup[] = "The saved Desktop setup credential is invalid";
constexpr char kWrongSetup[] =
    "The saved Desktop setup credential belongs to another server";
constexpr char kMalformedFrame[] = "credential request is malformed";
constexpr char kTooLargeFrame[] = "credential request is too large";
constexpr char kTrailingFrame[] = "trailing bytes after the credential frame";

bool IsGraphicAscii(std::string_view value) {
  for (unsigned char c : value) {
    if (c <= 0x20 || c >= 0x7f) {
      return false;
    }
  }
  return true;
}

bool HasControlByte(std::string_view value) {
  if (!base::IsStringUTF8(value)) {
    return true;
  }
  for (unsigned char c : value) {
    if (c < 0x20 || c == 0x7f) {
      return true;
    }
  }
  return false;
}

bool OriginMatches(const ApiOrigin& expected, std::string_view stored) {
  const std::optional<ApiOrigin> parsed = ParseApiOrigin(stored);
  return parsed && *parsed == expected;
}

base::expected<base::DictValue, std::string> ParseStored(
    std::string_view encoded) {
  if (encoded.size() > kMaxStoredSecretBytes) {
    return base::unexpected(std::string(kInvalidSession));
  }
  std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(encoded, base::JSON_PARSE_RFC);
  if (!dict) {
    return base::unexpected(std::string(kInvalidSession));
  }
  for (const auto [key, value] : *dict) {
    (void)value;
    if (key != "version" && key != "origin" && key != "token") {
      return base::unexpected(std::string(kInvalidSession));
    }
  }
  const base::Value* version = dict->Find("version");
  const base::Value* origin = dict->Find("origin");
  if (!version || !version->is_int() || version->GetInt() != 1 || !origin ||
      !origin->is_string()) {
    return base::unexpected(std::string(kInvalidSession));
  }
  return std::move(*dict);
}

}  // namespace

bool IsNamedKeychainService(std::string_view service) {
  return service == kEngineSessionService || service == kSetupAdminService ||
         service == kEdgeService || service == kMacosIdentityService ||
         service == kAndroidOwnerService;
}

bool IsKeychainAccount(std::string_view account) {
  if (account.size() != 64) {
    return false;
  }
  for (unsigned char c : account) {
    const bool digit = c >= '0' && c <= '9';
    const bool hex = c >= 'a' && c <= 'f';
    if (!digit && !hex) {
      return false;
    }
  }
  return true;
}

std::optional<ApiOrigin> ParseApiOrigin(std::string_view value) {
  if (value.empty() || value.size() > 2048) {
    return std::nullopt;
  }
  // Brace initialization. `const GURL url(std::string_view(value));` is a
  // function declaration, and this core target has to compile.
  const GURL url{std::string_view(value)};
  if (!url.is_valid() || !url.has_host() || url.host().empty()) {
    return std::nullopt;
  }
  std::string scheme(url.scheme());
  if (scheme == "ws") {
    scheme = "http";
  } else if (scheme == "wss") {
    scheme = "https";
  }
  if (scheme != "http" && scheme != "https") {
    return std::nullopt;
  }
  if (!url.username().empty() || !url.password().empty()) {
    return std::nullopt;
  }
  // host() keeps the brackets around an IPv6 literal. Desktop compares the
  // unbracketed form, and so does the loopback allowlist below.
  const std::string host(url.HostNoBracketsPiece());
  if (scheme == "http" && host != "127.0.0.1" && host != "localhost" &&
      host != "::1") {
    return std::nullopt;
  }
  const int port = url.EffectiveIntPort();
  if (port <= 0 || port > 65535) {
    return std::nullopt;
  }
  return ApiOrigin{std::move(scheme), host, port};
}

bool IsTrustedApiUrl(std::string_view url, const ApiOrigin& origin) {
  if (url.empty() || url.size() > 8192) {
    return false;
  }
  const GURL parsed{std::string_view(url)};
  if (!parsed.is_valid()) {
    return false;
  }
  const std::string scheme(parsed.scheme());
  if (scheme != "http" && scheme != "https" && scheme != "ws" &&
      scheme != "wss") {
    return false;
  }
  if (!parsed.username().empty() || !parsed.password().empty()) {
    return false;
  }
  if (!base::StartsWith(parsed.path(), "/api/magician/")) {
    return false;
  }
  const std::optional<ApiOrigin> got = ParseApiOrigin(parsed.spec());
  return got && *got == origin;
}

bool IsAllowedMethod(std::string_view method) {
  return method == "GET" || method == "POST" || method == "PUT" ||
         method == "PATCH" || method == "DELETE";
}

bool IsAllowedCallerHeader(std::string_view name) {
  return name == "accept" || name == "content-type";
}

base::expected<std::optional<std::string>, std::string> DecodeEngineSession(
    const ApiOrigin& origin,
    std::string_view encoded) {
  base::expected<base::DictValue, std::string> stored = ParseStored(encoded);
  if (!stored.has_value()) {
    return base::unexpected(stored.error());
  }
  const std::string* stored_origin = stored->FindString("origin");
  if (!stored_origin || !OriginMatches(origin, *stored_origin)) {
    return base::unexpected(std::string(kWrongSession));
  }
  const base::Value* token = stored->Find("token");
  if (!token || token->is_none()) {
    return std::optional<std::string>();
  }
  if (!token->is_string()) {
    return base::unexpected(std::string(kInvalidSession));
  }
  std::string value(
      base::TrimWhitespaceASCII(token->GetString(), base::TRIM_ALL));
  if (value.empty()) {
    return std::optional<std::string>();
  }
  if (value.size() > 16384 || !IsGraphicAscii(value)) {
    return base::unexpected(std::string(kInvalidToken));
  }
  return value;
}

base::expected<std::string, std::string> DecodeSetupToken(
    const ApiOrigin& origin,
    std::string_view encoded) {
  if (encoded.size() > kMaxStoredSecretBytes) {
    return base::unexpected(std::string(kInvalidSetup));
  }
  base::expected<base::DictValue, std::string> stored = ParseStored(encoded);
  if (!stored.has_value()) {
    return base::unexpected(std::string(kInvalidSetup));
  }
  const std::string* stored_origin = stored->FindString("origin");
  if (!stored_origin || !OriginMatches(origin, *stored_origin)) {
    return base::unexpected(std::string(kWrongSetup));
  }
  const base::Value* token = stored->Find("token");
  if (!token || !token->is_string()) {
    return base::unexpected(std::string(kInvalidSetup));
  }
  std::string value(
      base::TrimWhitespaceASCII(token->GetString(), base::TRIM_ALL));
  if (value.empty() || value.size() > 8192 || HasControlByte(value)) {
    return base::unexpected(std::string(kInvalidSetup));
  }
  return value;
}

CredentialFrame ParseCredentialFrame(std::string_view bytes) {
  CredentialFrame frame;
  if (bytes.size() < sizeof(uint32_t)) {
    frame.status = FrameStatus::kMalformed;
    return frame;
  }
  const uint32_t length =
      static_cast<uint32_t>(static_cast<unsigned char>(bytes[0])) |
      (static_cast<uint32_t>(static_cast<unsigned char>(bytes[1])) << 8) |
      (static_cast<uint32_t>(static_cast<unsigned char>(bytes[2])) << 16) |
      (static_cast<uint32_t>(static_cast<unsigned char>(bytes[3])) << 24);
  if (length > kMaxRequestFrameBytes) {
    frame.status = FrameStatus::kTooLarge;
    return frame;
  }
  if (bytes.size() < sizeof(uint32_t) + length) {
    frame.status = FrameStatus::kMalformed;
    return frame;
  }
  if (bytes.size() != sizeof(uint32_t) + length) {
    frame.status = FrameStatus::kTrailing;
    return frame;
  }
  frame.status = FrameStatus::kOk;
  frame.payload = bytes.substr(sizeof(uint32_t), length);
  return frame;
}

const char* FrameStatusText(FrameStatus status) {
  switch (status) {
    case FrameStatus::kOk:
      return "";
    case FrameStatus::kMalformed:
      return kMalformedFrame;
    case FrameStatus::kTooLarge:
      return kTooLargeFrame;
    case FrameStatus::kTrailing:
      return kTrailingFrame;
  }
  return kMalformedFrame;
}

base::FilePath CredentialSocketForHome(const base::FilePath& home,
                                       std::string_view os) {
  if (home.empty()) {
    return base::FilePath();
  }
  base::FilePath support;
  if (os == "macos") {
    support = home.Append("Library")
                  .Append("Application Support")
                  .Append("dev.magician.desktop");
  } else if (os == "linux") {
    support = home.Append(".config").Append("magician");
  } else {
    return base::FilePath();
  }
  return support.Append("run").Append("credential.sock");
}

}  // namespace magican::credential
