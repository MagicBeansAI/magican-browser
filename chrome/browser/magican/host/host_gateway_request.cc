// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_gateway_request.h"

#include <algorithm>
#include <optional>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "build/build_config.h"
#include "crypto/secure_util.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/helpers/host_speech_protocol.h"
#endif

namespace magican::host {
namespace {

constexpr size_t kHeaderLimit = 64 * 1024;
constexpr std::string_view kHeadEnd = "\r\n\r\n";

bool IsTokenCharacter(char ch) {
  return base::IsAsciiAlpha(ch) || base::IsAsciiDigit(ch) ||
         std::string_view("!#$%&'*+-.^`_|~").find(ch) != std::string_view::npos;
}

size_t BodyCeiling(std::string_view method, std::string_view path) {
  if (path.starts_with("/host/apps/macos/") ||
      path.starts_with("/host/apps/android/")) {
    return 256 * 1024;
  }
  if (method == "POST" && (path == "/host/speech/transcribe" ||
                           path == "/host/speech/synthesize")) {
#if BUILDFLAG(IS_MAC)
    return helpers::kMaxHostSpeechRequestBytes;
#else
    // The helper's 40 MiB limit (helpers/host_speech_protocol.h, macOS
    // only), so a Linux caller's audio is framed and answered 501 rather
    // than cut off.
    return 40 * 1024 * 1024;
#endif
  }
  return 512 * 1024;
}

bool IsExempt(std::string_view method, std::string_view path) {
  return (method == "GET" &&
          (path == "/health" || path == "/host/runtime/endpoints")) ||
         (method == "POST" && (path == "/host/ui/android-observation" ||
                               path == "/host/contextual-assist/open"));
}

bool TokenMatches(std::string_view expected, std::string_view presented) {
  return !expected.empty() &&
         crypto::SecureMemEqual(base::as_byte_span(expected),
                                base::as_byte_span(presented));
}

}  // namespace

base::expected<GatewayRequestHead, RequestFrameError> ParseGatewayRequestHead(
    std::string_view bytes) {
  const size_t end = bytes.find(kHeadEnd);
  if (end == std::string_view::npos) {
    // Up to three bytes can be an as-yet incomplete terminator.
    return base::unexpected(bytes.size() > kHeaderLimit + kHeadEnd.size() - 1
                                ? RequestFrameError::kInvalid
                                : RequestFrameError::kIncompleteHead);
  }
  const auto invalid = base::unexpected(RequestFrameError::kInvalid);
  const std::string_view header = bytes.substr(0, end);
  if (end > kHeaderLimit || !base::IsStringUTF8(header)) {
    return invalid;
  }
  const std::vector<std::string_view> lines = base::SplitStringPieceUsingSubstr(
      header, "\r\n", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL);
  if (lines.empty()) {
    return invalid;
  }
  const std::vector<std::string_view> parts = base::SplitStringPiece(
      lines.front(), " ", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL);
  if (parts.size() != 3 || parts[0].empty() ||
      !std::ranges::all_of(parts[0], IsTokenCharacter) ||
      (parts[2] != "HTTP/1.0" && parts[2] != "HTTP/1.1") ||
      (!parts[1].starts_with('/') && parts[1] != "*") ||
      !std::ranges::all_of(
          parts[1], [](unsigned char c) { return c > ' ' && c < 0x7f; })) {
    return invalid;
  }
  std::string_view path = parts[1].substr(0, parts[1].find('?'));
  while (path.size() > 1 && path.ends_with('/')) {
    path.remove_suffix(1);
  }
  GatewayRequestHead head;
  head.method = parts[0];
  head.path = path;
  std::optional<size_t> content_length;
  bool saw_host_token = false;
  bool saw_messages_token = false;
  for (const std::string_view line : base::span(lines).subspan(1u)) {
    const size_t colon = line.find(':');
    const std::string_view name = line.substr(0, colon);
    if (colon == std::string_view::npos || name.empty() ||
        !std::ranges::all_of(name, IsTokenCharacter)) {
      return invalid;
    }
    const std::string_view raw_value = line.substr(colon + 1);
    if (!std::ranges::all_of(raw_value, [](unsigned char c) {
          return c == '\t' || (c >= ' ' && c != 0x7f);
        })) {
      return invalid;
    }
    const std::string_view value =
        base::TrimWhitespaceASCII(raw_value, base::TRIM_ALL);
    if (base::EqualsCaseInsensitiveASCII(name, "transfer-encoding")) {
      return invalid;
    }
    if (base::EqualsCaseInsensitiveASCII(name, "content-length")) {
      size_t parsed = 0;
      if (content_length || value.empty() ||
          !std::ranges::all_of(value,
                               [](char c) { return base::IsAsciiDigit(c); }) ||
          !base::StringToSizeT(value, &parsed) ||
          parsed > BodyCeiling(head.method, path)) {
        return invalid;
      }
      content_length = parsed;
    } else if (base::EqualsCaseInsensitiveASCII(name,
                                                "x-magician-host-token")) {
      head.host_token = saw_host_token ? std::string_view() : value;
      saw_host_token = true;
    } else if (base::EqualsCaseInsensitiveASCII(name,
                                                "x-magician-imessage-token")) {
      head.messages_token = saw_messages_token ? std::string_view() : value;
      saw_messages_token = true;
    }
  }
  head.frame_size = end + kHeadEnd.size() + content_length.value_or(0);
  if (bytes.size() > head.frame_size) {
    return invalid;
  }
  return head;
}

RequestAdmission AdmitGatewayRequest(const GatewayRequestHead& head,
                                     std::string_view host_token,
                                     std::string_view messages_token) {
  if (IsExempt(head.method, head.path)) {
    return RequestAdmission::kAllowed;
  }
  if (!TokenMatches(host_token, head.host_token)) {
    return RequestAdmission::kHostToken;
  }
  if (head.method == "POST" && head.path == "/host/imessage/query" &&
      !TokenMatches(messages_token, head.messages_token)) {
    return RequestAdmission::kMessagesToken;
  }
  return RequestAdmission::kAllowed;
}

}  // namespace magican::host
