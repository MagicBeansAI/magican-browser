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
#include "base/strings/strcat.h"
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
  AuthenticatedFetch(SessionTag expected, bool long_running)
      : expected_(expected),
        transport_(long_running
                       ? credential::CreateUrlSessionTransportForAssist()
                       : credential::CreateUrlSessionTransport()) {}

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

std::optional<base::DictValue> PostScreen(
    const credential::ApiOrigin& selected,
    SessionTag expected,
    std::string_view path,
    const base::DictValue& body,
    bool long_running) {
  auto json = base::WriteJsonWithOptions(
      body, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
  if (!json || json->size() > credential::kMaxRequestBodyBytes) {
    return std::nullopt;
  }
  const auto origin = credential::CanonicalEdgeOrigin(selected);
  auto payload = base::WriteJson(
      base::DictValue()
          .Set("op", "fetch")
          .Set("url", base::StrCat({origin, path}))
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
  AuthenticatedFetch transport(expected, long_running);
  auto tcc = credential::CreateMacTccStatus();
  auto response = base::JSONReader::ReadDict(
      credential::HandleCredentialPayload(*payload, *sessions, transport, *tcc),
      base::JSON_PARSE_RFC);
  const auto* result = response ? response->FindString("body") : nullptr;
  if (!result || !response->FindBool("ok").value_or(false) ||
      response->FindInt("status") != 200 || result->size() > 32 * 1024 ||
      response->contains("body_encoding") || ConfiguredEngine() != selected ||
      CaptureCredentialTag(selected,
                           credential::EngineKeychainAccount(selected)) !=
          expected) {
    return std::nullopt;
  }
  return base::JSONReader::ReadDict(*result, base::JSON_PARSE_RFC);
}

std::optional<base::DictValue> ProjectCapture(const base::DictValue& capture,
                                             size_t max_files) {
  base::DictValue sanitized;
  for (const auto* key :
       {"capture_id", "mode", "thread_id", "session_id", "session_title",
        "source_app", "source_window_title"}) {
    if (const auto* value = capture.FindString(key);
        value && value->size() <= 800) {
      sanitized.Set(key, *value);
    }
  }
  const auto* attachments = capture.FindList("attachments");
  for (const auto* key : {"capture_id", "mode", "thread_id", "session_id"}) {
    const auto* value = sanitized.FindString(key);
    if (!value || value->empty()) {
      return std::nullopt;
    }
  }
  if (!sanitized.contains("session_title") || !attachments ||
      (max_files != 0 && attachments->empty()) ||
      attachments->size() > max_files) {
    return std::nullopt;
  }
  base::ListValue files;
  for (const auto& item : *attachments) {
    const auto* attachment = item.GetIfDict();
    if (!attachment) {
      return std::nullopt;
    }
    base::DictValue file;
    for (const auto* key : {"attachment_id", "stored_name", "mime_type"}) {
      const auto* value = attachment->FindString(key);
      if (!value || value->empty() || value->size() > 800) {
        return std::nullopt;
      }
      file.Set(key, *value);
    }
    const auto size = attachment->FindInt("size_bytes");
    if (!size || *size <= 0) {
      return std::nullopt;
    }
    file.Set("size_bytes", *size);
    files.Append(std::move(file));
  }
  sanitized.Set("attachments", std::move(files));
  return sanitized;
}

std::optional<base::DictValue> Stage(const credential::ApiOrigin& origin,
                                     SessionTag expected,
                                     base::DictValue metadata,
                                     std::string png) {
  // Screen pixels and credentials are kept separate. The helper supplies
  // only the existing capture metadata and never chooses the recipient.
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
  auto capture = PostScreen(origin, expected, "/api/magician/v2/screen/capture",
                            body, /*long_running=*/false);
  auto result = capture ? ProjectCapture(*capture, 1) : std::nullopt;
  if (!result) {
    return std::nullopt;
  }
  if (const auto* requested = body.FindString("session_id");
      requested && *requested != *result->FindString("session_id")) {
    return std::nullopt;
  }
  const auto size = (*result->FindList("attachments"))[0]
                        .GetDict()
                        .FindInt("size_bytes");
  if (static_cast<size_t>(*size) > kCaptureMaxBytes) {
    return std::nullopt;
  }
  return result;
}

std::optional<base::DictValue> RunScreenAction(
    const credential::ApiOrigin& origin,
    SessionTag expected,
    ScreenAction action,
    base::DictValue region) {
  constexpr std::string_view kCapture = "/api/magician/v2/screen/capture";
  constexpr std::string_view kClip = "/api/magician/v2/screen/clip/toggle";
  constexpr std::string_view kWatch = "/api/magician/v2/screen/observe/toggle";
  std::string_view path = kCapture;
  base::DictValue request;
  switch (action) {
    case ScreenAction::kAsk:
      request.Set("mode", "screenshot");
      break;
    case ScreenAction::kRegion:
      if (region.size() != 4 || !region.FindInt("x") || !region.FindInt("y") ||
          region.FindInt("width").value_or(0) <= 0 ||
          region.FindInt("height").value_or(0) <= 0) {
        return std::nullopt;
      }
      request.Set("mode", "region").Set("region_rect", std::move(region));
      break;
    case ScreenAction::kClip:
      path = kClip;
      break;
    case ScreenAction::kWatch:
      path = kWatch;
      break;
  }
  auto reply = PostScreen(origin, expected, path, request, path != kCapture);
  if (!reply) {
    return std::nullopt;
  }
  const auto* phase = reply->FindString("phase");
  if (action == ScreenAction::kWatch) {
    const auto* id = reply->FindString("observe_id");
    if (!phase || (*phase != "observing" && *phase != "stopped") || !id) {
      return std::nullopt;
    }
    std::string capture_id = *id;
    const auto* title = reply->FindString("purpose");
    reply->Set("session_title", title ? *title : "")
        .Set("capture_id", std::move(capture_id))
        .Set("mode", "observe")
        .Set("attachments", base::ListValue());
    return ProjectCapture(*reply, 0);
  }
  if (action == ScreenAction::kClip && (!phase || *phase != "staged")) {
    return std::nullopt;
  }
  return ProjectCapture(*reply, action == ScreenAction::kClip ? 9 : 1);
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
        return Stage(admitted, tag, std::move(metadata), std::move(png));
      },
      std::move(*origin), *tag);
}

ScreenActionRunner MakeConfiguredScreenActionRunner() {
  auto origin = ConfiguredEngine();
  if (!origin) {
    return {};
  }
  auto tag =
      CaptureCredentialTag(*origin, credential::EngineKeychainAccount(*origin));
  if (!tag) {
    return {};
  }
  return base::BindRepeating(
      [](const credential::ApiOrigin& admitted, SessionTag tag,
         ScreenAction action, base::DictValue region) {
        if (ConfiguredEngine() != admitted) {
          return std::optional<base::DictValue>();
        }
        return RunScreenAction(admitted, tag, action, std::move(region));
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
