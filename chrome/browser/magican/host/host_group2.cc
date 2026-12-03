// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_group2.h"

#include <sys/socket.h>

#include <algorithm>
#include <cerrno>
#include <utility>

#include "base/apple/bundle_locations.h"
#include "base/files/file_util.h"
#include "base/json/json_writer.h"
#include "base/posix/eintr_wrapper.h"
#include "base/time/time.h"
#include "chrome/browser/magican/helpers/host_speech_bridge.h"
#include "chrome/browser/magican/helpers/host_speech_protocol.h"
#include "chrome/browser/magican/helpers/socket.h"
#include "chrome/browser/magican/helpers/wire.h"
#include "chrome/browser/magican/settings/settings_store.h"

namespace magican::host {
namespace {

using helpers::HostSpeechOperation;

std::optional<HostSpeechOperation> Operation(std::string_view method,
                                             std::string_view path) {
  if (method == "GET" && path == "/host/speech/status") {
    return HostSpeechOperation::kStatus;
  }
  if (method == "POST" && path == "/host/speech/transcribe") {
    return HostSpeechOperation::kTranscribe;
  }
  if (method == "POST" && path == "/host/speech/synthesize") {
    return HostSpeechOperation::kSynthesize;
  }
  return std::nullopt;
}

bool ClientDisconnected(int fd) {
  char byte;
  // The HTTP request is already framed. Peek without consuming a second
  // request, and observe EOF/reset while waiting for the helper.
  const ssize_t read =
      HANDLE_EINTR(recv(fd, &byte, 1, MSG_PEEK | MSG_DONTWAIT));
  return read == 0 || (read < 0 && errno != EAGAIN && errno != EWOULDBLOCK);
}

RouteReply RetrySpeech() {
  return {
      503, "Service Unavailable",
      R"({"ok":false,"ready":false,"transient":true,"error":"Magican Helper speech is busy or unavailable"})",
      1};
}

RouteReply SpeechDisabled() {
  const auto executable = base::apple::OuterBundlePath()
                              .Append("Contents")
                              .Append("Helpers")
                              .Append(helpers::kHelperBundleName)
                              .Append("Contents")
                              .Append("MacOS")
                              .Append("magician-macos-speech-helper.bin");
  auto body = base::WriteJson(
      base::DictValue()
          .Set("available", false)
          .Set("stt_available", false)
          .Set("tts_available", false)
          .Set("helper_path", executable.value())
          .Set("helper_exists",
               executable.IsAbsolute() && base::PathExists(executable))
          .Set("stt_authorized", base::Value())
          .Set("stt_authorization_status", base::Value())
          .Set("reason", "host gateway disabled by desktop config")
          .Set("voices", base::ListValue()));
  return {200, "OK", body.value_or("{}")};
}

}  // namespace

std::optional<RouteReply> ReplyForHostGroup2(std::string_view method,
                                             std::string_view path,
                                             std::string_view body,
                                             int wake_fd,
                                             int client_fd) {
  const auto operation = Operation(method, path);
  if (!operation) {
    return std::nullopt;
  }
  if (*operation != HostSpeechOperation::kStatus &&
      body.size() > helpers::kMaxHostSpeechRequestBytes) {
    return RouteReply{
        413, "Payload Too Large",
        R"({"ok":false,"error":"speech request exceeds 40 MiB"})"};
  }
  if (*operation == HostSpeechOperation::kStatus) {
    auto config = settings::ReadConfigFile(
        settings::ConfigPathForHome(base::GetHomeDir(),
                                    settings::CurrentOsName()));
    auto enabled = config.has_value()
                       ? settings::ReadHostGatewayEnabled(*config)
                       : std::nullopt;
    if (!enabled) {
      return RetrySpeech();
    }
    if (!*enabled) {
      return SpeechDisabled();
    }
  }
  if (ClientDisconnected(client_fd)) {
    return RetrySpeech();
  }
  auto job = helpers::SubmitHostSpeech(
      *operation,
      *operation == HostSpeechOperation::kStatus ? std::string_view() : body);
  if (!job) {
    return RetrySpeech();
  }

  // Cancel promptly on caller disconnect or listener shutdown, including
  // while this request is queued behind an operation of the same type.
  for (;;) {
    const auto remaining = job->deadline() - base::TimeTicks::Now();
    if (!remaining.is_positive() || ClientDisconnected(client_fd) ||
        (wake_fd >= 0 && helpers::ControlClosed(wake_fd))) {
      job->Cancel();
      return RetrySpeech();
    }
    if (job->Wait(std::min(remaining, base::Milliseconds(100)))) {
      break;
    }
  }
  auto reply = job->TakeReply();
  if (!reply.status) {
    return RetrySpeech();
  }
  if (reply.status == 503) {
    return RouteReply{503, "Service Unavailable", std::move(reply.body), 1};
  }
  return RouteReply{reply.status,
                    reply.status == 200 ? "OK" : "Internal Server Error",
                    std::move(reply.body)};
}

}  // namespace magican::host
