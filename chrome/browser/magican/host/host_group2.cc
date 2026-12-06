// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_group2.h"

#include <sys/socket.h>

#include <algorithm>
#include <cerrno>
#include <utility>

#include "base/posix/eintr_wrapper.h"
#include "base/time/time.h"
#include "chrome/browser/magican/helpers/host_speech_bridge.h"
#include "chrome/browser/magican/helpers/host_speech_protocol.h"
#include "chrome/browser/magican/helpers/socket.h"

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

RouteReply RetrySpeech() {
  return {
      503, "Service Unavailable",
      R"({"ok":false,"ready":false,"transient":true,"error":"Magican Helper speech is busy or unavailable"})",
      1};
}

}  // namespace

bool SpeechClientSocketHasError(int fd) {
  char byte;
  // The request is fully framed. EOF may just mean the client closed its
  // write side and is still reading the reply. Only a hard error cancels.
  const ssize_t read =
      HANDLE_EINTR(recv(fd, &byte, 1, MSG_PEEK | MSG_DONTWAIT));
  return read < 0 && errno != EAGAIN && errno != EWOULDBLOCK;
}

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
  // The listener already admits the selected gateway at startup. A speech
  // status read uses the same signed helper as its two work routes.
  if (SpeechClientSocketHasError(client_fd)) {
    return RetrySpeech();
  }
  auto job = helpers::SubmitHostSpeech(
      *operation,
      *operation == HostSpeechOperation::kStatus ? std::string_view() : body);
  if (!job) {
    return RetrySpeech();
  }

  // Cancel on a hard socket error, listener shutdown, or deadline, including
  // while queued behind another operation of the same type.
  for (;;) {
    const auto remaining = job->deadline() - base::TimeTicks::Now();
    if (!remaining.is_positive() || SpeechClientSocketHasError(client_fd) ||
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
