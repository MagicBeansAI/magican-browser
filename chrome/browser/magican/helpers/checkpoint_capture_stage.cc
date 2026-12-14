// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/checkpoint_capture_stage.h"

#include <fcntl.h>
#include <sys/event.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/ref_counted.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/host/token_files.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "crypto/hash.h"
#include "url/gurl.h"

namespace magican::helpers {
namespace {

using SessionTag = decltype(crypto::hash::Sha256(std::string_view()));

// One fence belongs to one completion, first checked on the transport and
// then on UI. kevent with a zero timeout consumes notification state only. UI
// never reads either file or enters Keychain.
class NotchDeliveryWatch
    : public base::RefCountedThreadSafe<NotchDeliveryWatch> {
 public:
  explicit NotchDeliveryWatch(uint64_t engine_session)
      : engine_session_(engine_session), queue_(kqueue()) {}

  bool Arm(const base::FilePath& path) {
    if (!queue_.is_valid() || !path.IsAbsolute() ||
        fcntl(queue_.get(), F_SETFD, FD_CLOEXEC) < 0) {
      return false;
    }
    base::ScopedFD file(
        HANDLE_EINTR(open(path.value().c_str(),
                          O_EVTONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC)));
    struct stat info = {};
    if (!file.is_valid() || fstat(file.get(), &info) != 0 ||
        !S_ISREG(info.st_mode)) {
      return false;
    }
    struct kevent change;
    EV_SET(&change, file.get(), EVFILT_VNODE, EV_ADD | EV_CLEAR,
           NOTE_WRITE | NOTE_DELETE | NOTE_RENAME | NOTE_REVOKE | NOTE_ATTRIB,
           0, nullptr);
    if (HANDLE_EINTR(kevent(queue_.get(), &change, 1, nullptr, 0, nullptr)) !=
        0) {
      return false;
    }
    // Reject a replacement that raced open and registration.
    struct stat current = {};
    if (lstat(path.value().c_str(), &current) != 0 ||
        current.st_dev != info.st_dev || current.st_ino != info.st_ino) {
      return false;
    }
    files_.push_back(std::move(file));
    return true;
  }

  bool Current() {
    if (invalidated_ ||
        credential::EngineSessionGeneration() != engine_session_) {
      return false;
    }
    struct kevent event;
    struct timespec immediate = {};
    invalidated_ = kevent(queue_.get(), nullptr, 0, &event, 1, &immediate) != 0;
    return !invalidated_;
  }

 private:
  friend class base::RefCountedThreadSafe<NotchDeliveryWatch>;
  ~NotchDeliveryWatch() = default;

  const uint64_t engine_session_;
  const base::ScopedFD queue_;
  std::vector<base::ScopedFD> files_;
  bool invalidated_ = false;
};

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
   AuthenticatedFetch(SessionTag expected, bool long_running,
                      base::RepeatingCallback<bool()> authorize = {})
       : expected_(expected), authorize_(std::move(authorize)),
         transport_(long_running
                        ? credential::CreateUrlSessionTransportForAssist()
                        : credential::CreateUrlSessionTransport()) {}

   base::expected<credential::InboundHttp, std::string>
   Send(const credential::OutboundHttp &request) override {
     if (std::ranges::none_of(request.headers, [this](const auto &header) {
           return header.first == "authorization" &&
                  header.second.starts_with("Bearer ") &&
                  header.second.size() > 7 &&
                  crypto::hash::Sha256(
                      std::string_view(header.second).substr(7)) == expected_;
         })) {
       return base::unexpected(std::string("desktop_session_required"));
     }
     if (authorize_ && !authorize_.Run()) {
       return base::unexpected(std::string("screen_capture_cancelled"));
     }
     return transport_->Send(request);
   }

 private:
  const SessionTag expected_;
  const base::RepeatingCallback<bool()> authorize_;
  std::unique_ptr<credential::FetchTransport> transport_;
};

std::optional<base::DictValue>
RequestScreen(const credential::ApiOrigin &selected, SessionTag expected,
              std::string_view path, const base::DictValue *body,
              bool long_running = false,
              base::RepeatingCallback<bool()> authorize = {}) {
  const auto origin = credential::CanonicalEdgeOrigin(selected);
  auto request = base::DictValue()
                     .Set("op", "fetch")
                     .Set("url", base::StrCat({origin, path}))
                     .Set("origin", origin)
                     .Set("method", body ? "POST" : "GET")
                     .Set("read_session", true);
  if (body) {
    auto json = base::WriteJsonWithOptions(
        *body, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
    if (!json || json->size() > credential::kMaxRequestBodyBytes) {
      return std::nullopt;
    }
    request.Set("headers",
                base::DictValue().Set("content-type", "application/json"));
    request.Set("body", std::move(*json));
  }
  auto payload = base::WriteJson(request);
  if (!payload) {
    return std::nullopt;
  }
  auto sessions = credential::CreateLoginKeychain();
  AuthenticatedFetch transport(expected, long_running, std::move(authorize));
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

std::optional<base::DictValue>
Stage(const credential::ApiOrigin &origin, SessionTag expected,
      base::DictValue metadata, std::string png,
      const std::optional<ScreenCaptureScope> &scope,
      base::RepeatingCallback<bool()> authorize) {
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
  if (scope) {
    // The native HUD uses the configured engine session. Verify its actual
    // owner and Workspace using the same bearer fingerprint as the upload.
    const auto session = RequestScreen(
        origin, expected, "/api/magician/v2/auth/session", nullptr);
    const auto *principal =
        session ? session->FindString("principal") : nullptr;
    const auto *workspace =
        session ? session->FindString("workspace") : nullptr;
    if (!principal || *principal != scope->principal || !workspace ||
        *workspace != scope->workspace || !authorize || !authorize.Run()) {
      return std::nullopt;
    }
  }
  auto capture =
      RequestScreen(origin, expected, "/api/magician/v2/screen/capture", &body,
                    /*long_running=*/false, std::move(authorize));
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
    ScreenAction action) {
  // These routes opt in to the engine's recording-owner checks. Older
  // engines must refuse rather than falling back to their unscoped toggles.
  std::string_view path;
  switch (action) {
    case ScreenAction::kAsk:
    case ScreenAction::kRegion:
      return std::nullopt;
    case ScreenAction::kClip:
      path = "/api/magician/v2/screen/clip/owned/toggle";
      break;
    case ScreenAction::kWatch:
      path = "/api/magician/v2/screen/observe/owned/toggle";
      break;
  }
  const base::DictValue body;
  auto reply = RequestScreen(origin, expected, path, &body,
                             /*long_running=*/true);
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
    // DictValue::Set on an lvalue returns the stored Value, not the dict.
    reply->Set("session_title", title ? *title : "");
    reply->Set("capture_id", std::move(capture_id));
    reply->Set("mode", "observe");
    reply->Set("attachments", base::ListValue());
    return ProjectCapture(*reply, 0);
  }
  if (action == ScreenAction::kClip && (!phase || *phase != "staged")) {
    return std::nullopt;
  }
  return ProjectCapture(*reply, 9);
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
      [](const credential::ApiOrigin &admitted, SessionTag tag,
         base::DictValue metadata, std::string png,
         const std::optional<ScreenCaptureScope> &scope,
         base::RepeatingCallback<bool()> authorize)
          -> std::optional<base::DictValue> {
        if (ConfiguredEngine() != admitted) {
          return std::nullopt;
        }
        return Stage(admitted, tag, std::move(metadata), std::move(png), scope,
                     std::move(authorize));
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
         ScreenAction action) {
        if (ConfiguredEngine() != admitted) {
          return std::optional<base::DictValue>();
        }
        return RunScreenAction(admitted, tag, action);
      },
      std::move(*origin), *tag);
}

NotchDeliveryFence PinConfiguredNotchDelivery(
    const base::FilePath& runtime_root) {
  const auto engine_session = credential::EngineSessionGeneration();
  if (engine_session == 0) {
    return {};
  }
  auto watch = base::MakeRefCounted<NotchDeliveryWatch>(engine_session);
  if (!watch->Arm(settings::ConfigPathForHome(base::GetHomeDir(), "macos")) ||
      !watch->Arm(host::GatewayOwnerMarkerPath(runtime_root))) {
    return {};
  }
  return base::BindRepeating(&NotchDeliveryWatch::Current, std::move(watch));
}

NotchEngineReader MakeConfiguredNotchEngineReader() {
  auto origin = ConfiguredEngine();
  if (!origin) {
    return {};
  }
  const auto tag =
      CaptureCredentialTag(*origin, credential::EngineKeychainAccount(*origin));
  if (!tag) {
    return {};
  }
  return base::BindRepeating(
      [](const credential::ApiOrigin& admitted, SessionTag expected,
         std::string_view path) -> std::optional<base::DictValue> {
        if (path.size() > 4096 || !path.starts_with("/api/magician/v2/") ||
            ConfiguredEngine() != admitted) {
          return std::nullopt;
        }
        const auto engine = credential::CanonicalEdgeOrigin(admitted);
        const GURL url(base::StrCat({engine, path}));
        if (!url.is_valid() || url.has_ref() || url.has_username() ||
            url.has_password() ||
            (url.path() != "/api/magician/v2/feed/attention" &&
             url.path() != "/api/magician/v2/work/live" &&
             url.path() != "/api/magician/v2/vibedev/runs/live" &&
             url.path() != "/api/magician/v2/agents")) {
          return std::nullopt;
        }
        auto request = base::WriteJson(base::DictValue()
                                           .Set("op", "fetch")
                                           .Set("url", url.spec())
                                           .Set("origin", engine)
                                           .Set("method", "GET")
                                           .Set("read_session", true));
        if (!request) {
          return std::nullopt;
        }
        auto sessions = credential::CreateLoginKeychain();
        AuthenticatedFetch transport(expected, /*long_running=*/false);
        auto tcc = credential::CreateMacTccStatus();
        auto reply = base::JSONReader::ReadDict(
            credential::HandleCredentialPayload(*request, *sessions, transport,
                                                *tcc),
            base::JSON_PARSE_RFC);
        const auto* body = reply ? reply->FindString("body") : nullptr;
        const auto status = reply ? reply->FindInt("status") : std::nullopt;
        if (!body || !status || *status < 200 || *status > 599 ||
            body->size() > kNotchReadResponseBytes ||
            reply->contains("body_encoding") ||
            ConfiguredEngine() != admitted ||
            CaptureCredentialTag(admitted, credential::EngineKeychainAccount(
                                               admitted)) != expected) {
          return std::nullopt;
        }
        return base::DictValue().Set("status", *status).Set("body", *body);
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
