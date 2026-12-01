// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#import <AppKit/AppKit.h>
#include <dispatch/dispatch.h>

#include <string>
#include <utility>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/strings/string_number_conversions.h"
#include "base/time/time.h"
#include "chrome/browser/magican/helpers/socket.h"
#include "chrome/browser/magican/helpers/surfaces_mac.h"
#include "chrome/browser/magican/helpers/wire.h"

namespace magican::helpers {

namespace {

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
  Channel channel(std::move(peer));
  auto hello = channel.Receive(deadline);
  if (!hello || hello->kind != Message::Kind::kRequest ||
      hello->name != "hello" || !hello->payload.empty() ||
      !channel.Send({Message::Kind::kResult, hello->id, {}, {}}, deadline) ||
      !channel.Send({Message::Kind::kEvent, 0, "ready", {}}, deadline)) {
    return;
  }

  // The browser pings every ten seconds. Exit if its worker stops
  // supervising us even when the browser process still holds its socket.
  constexpr auto kBrowserIdleTimeout = base::Seconds(20);
  for (;;) {
    @autoreleasepool {
      auto request =
          channel.Receive(base::TimeTicks::Now() + kBrowserIdleTimeout);
      if (!request) {
        return;
      }
      if (request->kind != Message::Kind::kRequest) {
        return;
      }

      constexpr auto kReplyTimeout = base::Seconds(3);
      deadline = base::TimeTicks::Now() + kReplyTimeout;
      Message reply{Message::Kind::kResult, request->id, {}, {}};
      if (request->name == "stop" && request->payload.empty()) {
        dispatch_sync(dispatch_get_main_queue(), ^{
          CloseSurfaces();
        });
        channel.Send(reply, deadline);
        return;
      }

      if (request->name.starts_with("surface.")) {
        // All window and WebKit state belongs to the AppKit thread. If it
        // stops responding, the browser's I/O deadline still ends the peer.
        auto* response = &reply;
        const auto* command = &*request;
        dispatch_sync(dispatch_get_main_queue(), ^{
          *response = HandleSurfaceRequest(*command);
        });
      } else if (request->name != "ping" || !request->payload.empty()) {
        reply.kind = Message::Kind::kError;
        reply.payload.Set("code", "unsupported_method");
      }
      if (!channel.Send(reply, deadline)) {
        return;
      }
      const std::string* state = reply.payload.FindString("state");
      const std::string* label = request->payload.FindString("label");
      if (reply.kind == Message::Kind::kResult && state && label &&
          !channel.Send(
              {Message::Kind::kEvent, 0, "surface.state",
               base::DictValue().Set("label", *label).Set("state", *state)},
              deadline)) {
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
