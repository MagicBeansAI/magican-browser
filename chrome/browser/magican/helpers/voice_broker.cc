// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/voice_broker.h"

#include <utility>

#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"

namespace magican::helpers {
namespace {

struct Registration {
  base::Lock lock;
  BrowserVoiceTransportFactory factory GUARDED_BY(lock);
};

Registration& GetRegistration() {
  static base::NoDestructor<Registration> registration;
  return *registration;
}

}  // namespace

bool ShouldClearVoicePlayback(std::string_view kind,
                              std::optional<bool> interrupted) {
  return (kind == "audio.output.ended" || kind == "response.interrupted") &&
         interrupted.value_or(kind == "response.interrupted");
}

std::optional<BrowserVoiceEndpoint> GetBrowserVoiceEndpoint(
    BrowserVoiceOperation operation,
    std::string_view session_id) {
  constexpr std::string_view kMedia = "/api/magician/v2/media";
  if (session_id.empty()) {
    switch (operation) {
      case BrowserVoiceOperation::kStartSession:
        return BrowserVoiceEndpoint{"POST",
                                    base::StrCat({kMedia, "/sessions"})};
      case BrowserVoiceOperation::kVoiceNote:
        return BrowserVoiceEndpoint{"POST",
                                    base::StrCat({kMedia, "/voice-notes"})};
      case BrowserVoiceOperation::kVoiceNoteEvent:
        return BrowserVoiceEndpoint{
            "POST", base::StrCat({kMedia, "/voice-notes/events"})};
      case BrowserVoiceOperation::kReadDefaultThread:
        return BrowserVoiceEndpoint{
            "GET", "/api/magician/v2/ui-threads/desktop-general"};
      case BrowserVoiceOperation::kCreateDefaultThread:
        return BrowserVoiceEndpoint{"POST", "/api/magician/v2/ui-threads"};
      default:
        return std::nullopt;
    }
  }
  if (session_id.size() > 128 ||
      !base::ContainsOnlyChars(session_id,
                               "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKL"
                               "MNOPQRSTUVWXYZ0123456789-_")) {
    return std::nullopt;
  }
  const auto session = base::StrCat({kMedia, "/sessions/", session_id});
  switch (operation) {
    case BrowserVoiceOperation::kSessionEvent:
      return BrowserVoiceEndpoint{"POST", base::StrCat({session, "/events"})};
    case BrowserVoiceOperation::kHeartbeat:
      return BrowserVoiceEndpoint{"POST",
                                  base::StrCat({session, "/heartbeat"})};
    case BrowserVoiceOperation::kEndSession:
      return BrowserVoiceEndpoint{"DELETE", session};
    case BrowserVoiceOperation::kControlSocket:
      return BrowserVoiceEndpoint{
          "GET", base::StrCat({kMedia, "/voice/", session_id, "/control"})};
    default:
      return std::nullopt;
  }
}

void RegisterBrowserVoiceTransportFactory(
    BrowserVoiceTransportFactory factory) {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  registration.factory = std::move(factory);
}

BrowserVoiceTransportFactory GetBrowserVoiceTransportFactory() {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  return registration.factory;
}

}  // namespace magican::helpers
