// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_group2.h"

#include <algorithm>
#include <utility>

#include "base/apple/bundle_locations.h"
#include "base/files/file_util.h"
#include "base/json/json_writer.h"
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

RouteReply Unavailable(
    HostSpeechOperation operation,
    const char* reason = "Magican Helper speech is busy or unavailable") {
  if (operation != HostSpeechOperation::kStatus) {
    return {
        500, "Internal Server Error",
        R"({"ok":false,"error":"Magican Helper speech is busy or unavailable"})"};
  }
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
          .Set("reason", reason)
          .Set("voices", base::ListValue()));
  return {200, "OK", body.value_or("{}")};
}

}  // namespace

std::optional<RouteReply> ReplyForHostGroup2(std::string_view method,
                                             std::string_view path,
                                             std::string_view body,
                                             int wake_fd) {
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
        settings::ConfigPathForHome(base::GetHomeDir(), "macos"));
    auto enabled = config.has_value()
                       ? settings::ReadHostGatewayEnabled(*config)
                       : std::nullopt;
    if (!enabled) {
      return Unavailable(*operation, "host gateway settings unavailable");
    }
    if (!*enabled) {
      return Unavailable(*operation, "host gateway disabled by desktop config");
    }
  }
  auto job = helpers::SubmitHostSpeech(
      *operation,
      *operation == HostSpeechOperation::kStatus ? std::string_view() : body);
  if (!job) {
    return Unavailable(*operation);
  }

  // Bound the synchronous host worker and observe listener shutdown without
  // leaving a detached speech operation in the helper.
  for (;;) {
    const auto remaining = job->deadline() - base::TimeTicks::Now();
    if (!remaining.is_positive() ||
        (wake_fd >= 0 && helpers::ControlClosed(wake_fd))) {
      job->Cancel();
      return Unavailable(*operation);
    }
    if (job->Wait(std::min(remaining, base::Milliseconds(100)))) {
      break;
    }
  }
  auto reply = job->TakeReply();
  if (!reply.status) {
    return Unavailable(*operation);
  }
  const char* reason = reply.status == 200 ? "OK" : "Internal Server Error";
  return RouteReply{reply.status, reason, std::move(reply.body)};
}

}  // namespace magican::host
