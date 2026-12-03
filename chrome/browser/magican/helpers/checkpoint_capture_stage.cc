// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/checkpoint_capture_stage.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "base/base64.h"
#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "crypto/hash.h"
#include "url/gurl.h"

namespace magican::helpers {
namespace {

using SessionTag = decltype(crypto::hash::Sha256(std::string_view()));

std::optional<credential::ApiOrigin> ConfiguredEngine() {
  auto file = settings::ReadConfigFile(
      settings::ConfigPathForHome(base::GetHomeDir(), "macos"));
  auto selection = file ? settings::ReadVoiceSettings(*file) : std::nullopt;
  if (!selection || !GURL(selection->engine_origin).SchemeIsHTTPOrHTTPS()) {
    return std::nullopt;
  }
  return credential::ParseApiOrigin(selection->engine_origin);
}

std::optional<SessionTag> CaptureCredentialTag(
    const credential::ApiOrigin& origin,
    std::string_view account) {
  auto store = credential::CreateLoginKeychain();
  auto blob = store->Read(credential::kEngineSessionService, account);
  if (!blob.has_value() || !*blob) {
    return std::nullopt;
  }
  auto decoded = credential::DecodeEngineSession(origin, **blob);
  std::ranges::fill(base::span(**blob), '\0');
  if (!decoded.has_value() || !*decoded || (**decoded).empty()) {
    return std::nullopt;
  }
  auto tag = crypto::hash::Sha256(**decoded);
  std::ranges::fill(base::span(**decoded), '\0');
  return tag;
}

// The normal Desktop fetch may try unauthenticated when its session is
// missing. A window image crosses the network only with a valid bearer.
class AuthenticatedFetch final : public credential::FetchTransport {
 public:
  explicit AuthenticatedFetch(SessionTag expected)
      : expected_(expected),
        transport_(credential::CreateUrlSessionTransport()) {}

  base::expected<credential::InboundHttp, std::string> Send(
      const credential::OutboundHttp& request) override {
    if (std::ranges::none_of(request.headers, [this](const auto& header) {
          return header.first == "authorization" &&
                 header.second.starts_with("Bearer ") &&
                 header.second.size() > 7 &&
                 crypto::hash::Sha256(
                     std::string_view(header.second).substr(7)) == expected_;
        })) {
      return base::unexpected(std::string("desktop_session_required"));
    }
    return transport_->Send(request);
  }

 private:
  const SessionTag expected_;
  std::unique_ptr<credential::FetchTransport> transport_;
};

std::optional<base::DictValue> Stage(const std::string& origin,
                                     SessionTag expected,
                                     base::DictValue metadata,
                                     std::string png) {
  // Do not forward miscellaneous fields from the helper or permit a URL,
  // token, header or account override in that connection.
  const auto* rect = metadata.FindDict("region_rect");
  if (!rect || png.empty() || png.size() > kCaptureMaxBytes) {
    return std::nullopt;
  }
  auto body = base::DictValue()
                  .Set("mode", "provided_region")
                  .Set("region_rect", rect->Clone())
                  .Set("image_b64", base::Base64Encode(png));
  for (const auto* key : {"session_id", "source_app", "source_window_title"}) {
    if (const auto* value = metadata.FindString(key);
        value && value->size() <= 800) {
      body.Set(key, *value);
    }
  }
  auto json = base::WriteJsonWithOptions(
      body, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
  if (!json || json->size() > credential::kMaxRequestBodyBytes) {
    return std::nullopt;
  }
  auto payload = base::WriteJson(
      base::DictValue()
          .Set("op", "fetch")
          .Set("url", origin + "/api/magician/v2/screen/capture")
          .Set("origin", origin)
          .Set("method", "POST")
          .Set("read_session", true)
          .Set("headers",
               base::DictValue().Set("content-type", "application/json"))
          .Set("body", std::move(*json)));
  if (!payload) {
    return std::nullopt;
  }
  auto sessions = credential::CreateLoginKeychain();
  AuthenticatedFetch transport(expected);
  auto tcc = credential::CreateMacTccStatus();
  auto response = base::JSONReader::ReadDict(
      credential::HandleCredentialPayload(*payload, *sessions, transport, *tcc),
      base::JSON_PARSE_RFC);
  const auto* result = response ? response->FindString("body") : nullptr;
  if (!result || !response->FindBool("ok").value_or(false) ||
      response->FindInt("status") != 200 || result->size() > 32 * 1024 ||
      response->contains("body_encoding")) {
    return std::nullopt;
  }
  auto capture = base::JSONReader::ReadDict(*result, base::JSON_PARSE_RFC);
  if (!capture) {
    return std::nullopt;
  }
  base::DictValue sanitized;
  for (const auto* key :
       {"capture_id", "mode", "thread_id", "session_id", "session_title",
        "source_app", "source_window_title"}) {
    if (const auto* value = capture->FindString(key)) {
      sanitized.Set(key, *value);
    }
  }
  const auto* attachments = capture->FindList("attachments");
  if (!sanitized.contains("capture_id") || !sanitized.contains("thread_id") ||
      !sanitized.contains("session_id") ||
      !sanitized.contains("session_title") || !attachments ||
      attachments->size() != 1) {
    return std::nullopt;
  }
  if (const auto* requested = body.FindString("session_id");
      requested && *requested != *sanitized.FindString("session_id")) {
    return std::nullopt;
  }
  const auto* attachment = (*attachments)[0].GetIfDict();
  if (!attachment) {
    return std::nullopt;
  }
  base::DictValue file;
  for (const auto* key : {"attachment_id", "stored_name", "mime_type"}) {
    const auto* value = attachment->FindString(key);
    if (!value) {
      return std::nullopt;
    }
    file.Set(key, *value);
  }
  const auto size = attachment->FindInt("size_bytes");
  if (!size || *size <= 0 || static_cast<size_t>(*size) > kCaptureMaxBytes) {
    return std::nullopt;
  }
  file.Set("size_bytes", *size);
  sanitized.Set("attachments", base::ListValue().Append(std::move(file)));
  return sanitized;
}

}  // namespace

ScreenCaptureStager MakeConfiguredCaptureStager() {
  auto origin = ConfiguredEngine();
  if (!origin) {
    return {};
  }
  const auto account = credential::EngineKeychainAccount(*origin);
  auto tag = CaptureCredentialTag(*origin, account);
  if (!tag) {
    return {};
  }
  return base::BindRepeating(
      [](const credential::ApiOrigin& admitted, SessionTag tag,
         base::DictValue metadata,
         std::string png) -> std::optional<base::DictValue> {
        if (ConfiguredEngine() != admitted) {
          return std::nullopt;
        }
        return Stage(credential::CanonicalEdgeOrigin(admitted), tag,
                     std::move(metadata), std::move(png));
      },
      std::move(*origin), *tag);
}

base::RepeatingCallback<bool()> BindHelperEngineScope() {
  auto origin = ConfiguredEngine();
  std::optional<SessionTag> tag;
  if (origin) {
    tag = CaptureCredentialTag(*origin,
                               credential::EngineKeychainAccount(*origin));
  }
  return base::BindRepeating(
      [](const std::optional<credential::ApiOrigin>& admitted,
         const std::optional<SessionTag>& tag) {
        const auto current = ConfiguredEngine();
        return current == admitted &&
               (!current || CaptureCredentialTag(
                                *current, credential::EngineKeychainAccount(
                                              *current)) == tag);
      },
      std::move(origin), tag);
}

}  // namespace magican::helpers
