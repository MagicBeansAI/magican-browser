// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#import <AppKit/AppKit.h>
#include <dispatch/dispatch.h>

#include <utility>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/strings/string_number_conversions.h"
#include "base/time/time.h"
#include "chrome/browser/magican/helpers/socket.h"
#include "chrome/browser/magican/helpers/wire.h"

namespace magican::helpers {

namespace {

void Serve(const base::FilePath& path, int pid) {
  auto deadline = base::TimeTicks::Now() + kHandshakeTimeout;
  auto peer = ConnectToBrowser(path, pid, deadline);
  if (!peer.is_valid()) {
    return;
  }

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
  while (auto request =
             channel.Receive(base::TimeTicks::Now() + kBrowserIdleTimeout)) {
    if (request->kind != Message::Kind::kRequest) {
      return;
    }

    constexpr auto kReplyTimeout = base::Seconds(3);
    deadline = base::TimeTicks::Now() + kReplyTimeout;
    if (request->name == "ping" && request->payload.empty()) {
      if (!channel.Send({Message::Kind::kResult, request->id, {}, {}},
                        deadline)) {
        return;
      }
    } else {
      base::DictValue error;
      error.Set("code", "unsupported_method");
      if (!channel.Send(
              {Message::Kind::kError, request->id, {}, std::move(error)},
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
        [NSApp terminate:nil];
      });
    });
    [NSApp run];
  }
  return 0;
}
