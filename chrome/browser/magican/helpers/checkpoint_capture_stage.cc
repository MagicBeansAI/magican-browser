// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/checkpoint_capture_stage.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "base/base64.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::helpers {
namespace {

// The normal Desktop fetch may try unauthenticated when its session is
// missing. A window image crosses the network only with a valid bearer.
class AuthenticatedFetch final : public credential::FetchTransport {
 public:
  AuthenticatedFetch() : transport_(credential::CreateUrlSessionTransport()) {}

  base::expected<credential::InboundHttp, std::string> Send(
      const credential::OutboundHttp& request) override {
    if (std::ranges::none_of(request.headers, [](const auto& header) {
          return header.first == "authorization" &&
                 header.second.starts_with("Bearer ") &&
                 header.second.size() > 7;
        })) {
      return base::unexpected(std::string("desktop_session_required"));
    }
    return transport_->Send(request);
  }

 private:
  std::unique_ptr<credential::FetchTransport> transport_;
};

std::optional<base::DictValue> Stage(const std::string& origin,
                                     const std::string& account,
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
          .Set("account", account)
          .Set("headers",
               base::DictValue().Set("content-type", "application/json"))
          .Set("body", std::move(*json)));
  if (!payload) {
    return std::nullopt;
  }
  auto sessions = credential::CreateLoginKeychain();
  AuthenticatedFetch transport;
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

ScreenCaptureStager MakeCheckpointCaptureStager(std::string origin,
                                                std::string account) {
  const GURL origin_url(origin);
  if (!origin_url.is_valid() || origin_url.has_username() ||
      origin_url.has_password() ||
      (origin_url.has_path() && origin_url.path_piece() != "/") ||
      origin_url.has_query() || origin_url.has_ref() ||
      !credential::IsKeychainAccount(account)) {
    return {};
  }
  auto selected_origin = url::Origin::Create(origin_url).Serialize();
  if (!credential::ParseApiOrigin(selected_origin)) {
    return {};
  }
  return base::BindRepeating(&Stage, std::move(selected_origin),
                             std::move(account));
}

}  // namespace magican::helpers
