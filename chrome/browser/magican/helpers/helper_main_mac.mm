// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#import <AppKit/AppKit.h>
#include <dispatch/dispatch.h>

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

#include "base/at_exit.h"
#include "base/base64.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/memory/ref_counted.h"
#include "base/strings/string_number_conversions.h"
#include "base/time/time.h"
#include "chrome/browser/magican/helpers/desktop_duties.h"
#include "chrome/browser/magican/helpers/host_speech_mac.h"
#include "chrome/browser/magican/helpers/socket.h"
#include "chrome/browser/magican/helpers/surfaces_mac.h"
#include "chrome/browser/magican/helpers/voice_mac.h"
#include "chrome/browser/magican/helpers/wire.h"

namespace magican::helpers {

namespace {

constexpr auto kReplyTimeout = base::Seconds(3);

// The worker reads requests. The serial queue orders all writes, including
// state transitions posted by AppKit, without blocking the AppKit thread.
class HelperSession : public base::RefCountedThreadSafe<HelperSession> {
 public:
  explicit HelperSession(base::ScopedFD peer) : channel_(std::move(peer)) {}

  std::optional<Message> Receive(base::TimeTicks deadline,
                                 bool* timed_out = nullptr) {
    return channel_.Receive(deadline, timed_out);
  }

  std::optional<SpeechFiles> ReceiveSpeechFiles(base::TimeTicks deadline) {
    return channel_.ReceiveSpeechFiles(deadline);
  }

  bool Send(const Message& message, base::TimeTicks deadline) {
    const Message* outbound = &message;
    __block bool sent = false;
    dispatch_sync(sender_, ^{
      sent = SendOnQueue(*outbound, deadline);
    });
    return sent;
  }

  void PostEvent(Message message) {
    const auto session = base::WrapRefCounted(this);
    const auto frame =
        base::MakeRefCounted<base::RefCountedData<Message>>(std::move(message));
    const auto deadline = base::TimeTicks::Now() + kReplyTimeout;
    dispatch_async(sender_, ^{
      session->SendOnQueue(frame->data, deadline);
    });
  }

  void PostSurfaceState(std::string label,
                        std::string lease,
                        std::string state) {
    PostEvent({Message::Kind::kEvent, 0, "surface.state",
               base::DictValue()
                   .Set("label", label)
                   .Set("lease", lease)
                   .Set("state", state)});
  }

 private:
  friend class base::RefCountedThreadSafe<HelperSession>;
  ~HelperSession() = default;

  bool SendOnQueue(const Message& message, base::TimeTicks deadline) {
    if (send_failed_) {
      return false;
    }
    send_failed_ = !channel_.Send(message, deadline);
    return !send_failed_;
  }

  Channel channel_;
  const dispatch_queue_t sender_ =
      dispatch_queue_create("ai.magicbeans.magican.helper.send",
                            DISPATCH_QUEUE_SERIAL);
  bool send_failed_ = false;
};

void Serve(const base::FilePath& path, int pid) {
  auto deadline = base::TimeTicks::Now() + kHandshakeTimeout;
  auto peer = ConnectToBrowser(path, pid, deadline);
  if (!peer.is_valid()) {
    return;
  }

  auto owner_lock = ReceiveOwnerLock(peer.get(), deadline);
  if (!owner_lock.is_valid()) {
    return;
  }
  // The kernel closes this reference at process exit, after AppKit teardown.
  // The browser may have already lost its reference if it crashed.
  static_cast<void>(owner_lock.release());
  const auto session = base::MakeRefCounted<HelperSession>(std::move(peer));
  const auto emit_state =
      base::BindRepeating(&HelperSession::PostSurfaceState, session);
  auto hello = session->Receive(deadline);
  if (!hello || hello->kind != Message::Kind::kRequest ||
      hello->name != "hello" || !hello->payload.empty() ||
      !session->Send({Message::Kind::kResult, hello->id, {}, {}}, deadline) ||
      !session->Send({Message::Kind::kEvent, 0, "ready", {}}, deadline)) {
    return;
  }

  // The browser pings every ten seconds. Exit if its worker stops
  // supervising us even when the browser process still holds its socket.
  constexpr auto kBrowserIdleTimeout = base::Seconds(20);
  auto voice = VoiceSession::Create(
      base::BindRepeating(&HelperSession::PostEvent, session));
  HostSpeechSession host_speech;
  HostSpeechSession speech_status;
  base::ScopedClosureRunner cancel_speech(base::BindOnce(
      [](HostSpeechSession* media, HostSpeechSession* status) {
        media->Cancel();
        status->Cancel();
      },
      base::Unretained(&host_speech), base::Unretained(&speech_status)));
  auto idle_deadline = base::TimeTicks::Now() + kBrowserIdleTimeout;
  std::string draw_input;
  for (;;) {
    @autoreleasepool {
      auto receive_deadline = idle_deadline;
      if (voice->active()) {
        for (int count = 0; count < 4; ++count) {
          auto event = voice->TakeEvent();
          if (!event) {
            break;
          }
          if (!session->Send(*event, base::TimeTicks::Now() + kReplyTimeout)) {
            return;
          }
        }
        receive_deadline = std::min(
            receive_deadline, base::TimeTicks::Now() + base::Milliseconds(10));
      }
      bool timed_out = false;
      auto request = session->Receive(receive_deadline, &timed_out);
      if (!request) {
        if (timed_out && base::TimeTicks::Now() < idle_deadline) {
          continue;
        }
        return;
      }
      idle_deadline = base::TimeTicks::Now() + kBrowserIdleTimeout;
      if (request->kind == Message::Kind::kEvent &&
          request->name == "voice.gesture") {
        Message response = voice->Handle(*request);
        if (response.kind == Message::Kind::kError) {
          if (const auto* lease = request->payload.FindString("lease")) {
            response.payload.Set("lease", *lease);
            response.kind = Message::Kind::kEvent;
            response.name = "voice.error";
            if (!session->Send(response,
                               base::TimeTicks::Now() + kReplyTimeout)) {
              return;
            }
          }
        }
        continue;
      }
      if (request->kind != Message::Kind::kRequest) {
        return;
      }
      if (request->name == "speech.prepare") {
        const auto* name = request->payload.FindString("operation");
        auto operation = name ? ParseHostSpeechOperation(*name) : std::nullopt;
        auto& slot = operation == HostSpeechOperation::kStatus ? speech_status
                                                               : host_speech;
        const bool ready =
            request->payload.size() == 1 && operation && slot.CanStart();
        deadline = base::TimeTicks::Now() + kReplyTimeout;
        Message reply{ready ? Message::Kind::kResult : Message::Kind::kError,
                      request->id,
                      {},
                      {}};
        if (!ready) {
          reply.payload.Set("code", "speech_prepare_refused");
        }
        if (!session->Send(reply, deadline)) {
          return;
        }
        if (ready) {
          auto files = session->ReceiveSpeechFiles(deadline);
          if (!files || !slot.Start(*operation, std::move(*files))) {
            return;
          }
        }
        continue;
      }
      if (request->name == "desktop.draw.part") {
        const auto& payload = request->payload;
        const auto offset = payload.FindInt("offset");
        const auto* encoded = payload.FindString("base64");
        const auto final = payload.FindBool("final");
        std::string part;
        if (offset == 0) {
          draw_input.clear();
        }
        const bool valid =
            offset && *offset >= 0 && encoded && final &&
            static_cast<size_t>(*offset) == draw_input.size() &&
            base::Base64Decode(*encoded, &part) && !part.empty() &&
            part.size() <= kCaptureChunkBytes &&
            part.size() <= kDrawMaxRequestBytes - draw_input.size();
        if (!valid || !*final) {
          Message reply{valid ? Message::Kind::kResult : Message::Kind::kError,
                        request->id,
                        {},
                        {}};
          if (valid) {
            draw_input.append(part);
          } else {
            draw_input.clear();
            reply.payload.Set("code", "invalid_draw_part");
          }
          if (!session->Send(reply, base::TimeTicks::Now() + kReplyTimeout)) {
            return;
          }
          continue;
        }
        draw_input.append(part);
        auto body = base::JSONReader::ReadDict(std::exchange(draw_input, {}),
                                               base::JSON_PARSE_RFC);
        if (!body) {
          if (!session->Send(
                  {Message::Kind::kError,
                   request->id,
                   {},
                   base::DictValue().Set("code", "invalid_draw_body")},
                  base::TimeTicks::Now() + kReplyTimeout)) {
            return;
          }
          continue;
        }
        request->name = "desktop.draw";
        request->payload = std::move(*body);
      }

      deadline = base::TimeTicks::Now() + kReplyTimeout;
      Message reply{Message::Kind::kResult, request->id, {}, {}};
      if (request->name == "stop" && request->payload.empty()) {
        host_speech.Cancel();
        speech_status.Cancel();
        voice.reset();
        dispatch_sync(dispatch_get_main_queue(), ^{
          CloseSurfaces();
        });
        session->Send(reply, deadline);
        return;
      }

      if (request->name == "speech.poll" || request->name == "speech.cancel") {
        auto status_slot = request->payload.FindBool("status");
        if (request->payload.size() != 1 || !status_slot) {
          reply.kind = Message::Kind::kError;
          reply.payload.Set("code", "invalid_speech_slot");
        } else {
          auto& slot = *status_slot ? speech_status : host_speech;
          if (request->name == "speech.poll") {
            reply = slot.Poll(request->id);
          } else {
            slot.Cancel();
          }
        }
      } else if (request->name.starts_with("voice.") ||
                 request->name == "helper.permissions") {
        reply = voice->Handle(*request);
      } else if (request->name.starts_with("surface.") ||
                 request->name.starts_with("desktop.") ||
                 request->name == "hud.capture.complete") {
        // All window and WebKit state belongs to the AppKit thread. If it
        // stops responding, the browser's I/O deadline still ends the peer.
        auto* response = &reply;
        const auto* command = &*request;
        dispatch_sync(dispatch_get_main_queue(), ^{
          *response = HandleSurfaceRequest(
              *command, emit_state,
              base::BindRepeating(&HelperSession::PostEvent, session));
        });
      } else if (request->name != "ping" || !request->payload.empty()) {
        reply.kind = Message::Kind::kError;
        reply.payload.Set("code", "unsupported_method");
      }
      if (!session->Send(reply, deadline)) {
        return;
      }
    }
  }
}

}  // namespace

}  // namespace magican::helpers

int main(int argc, const char** argv) {
  @autoreleasepool {
    base::AtExitManager at_exit;
    base::CommandLine::Init(argc, argv);
    const auto& command_line = *base::CommandLine::ForCurrentProcess();
    const auto path =
        command_line.GetSwitchValuePath(magican::helpers::kSocketSwitch);
    int pid = 0;
    if (!path.IsAbsolute() ||
        !base::StringToInt(command_line.GetSwitchValueASCII(
                               magican::helpers::kBrowserPidSwitch),
                           &pid) ||
        pid <= 0) {
      return 1;
    }

    [NSApplication sharedApplication];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
      @autoreleasepool {
        magican::helpers::Serve(path, pid);
      }
      dispatch_async(dispatch_get_main_queue(), ^{
        magican::helpers::CloseSurfaces();
        [NSApp terminate:nil];
      });
    });
    [NSApp run];
  }
  return 0;
}
