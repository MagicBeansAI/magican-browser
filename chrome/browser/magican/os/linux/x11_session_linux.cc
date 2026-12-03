// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/x11_session_linux.h"

#include <stdint.h>

#include <memory>
#include <vector>

#include "base/functional/callback_helpers.h"
#include "base/threading/scoped_blocking_call.h"
#include "ui/gfx/x/connection.h"
#include "ui/gfx/x/future.h"
#include "ui/gfx/x/xinput.h"
#include "ui/gfx/x/xproto.h"

namespace magican::os {

namespace {

// A private connection used and destroyed on the calling thread.
std::unique_ptr<x11::Connection> OpenDisplay() {
  auto connection = std::make_unique<x11::Connection>();
  if (!connection->Ready()) {
    return nullptr;
  }
  // The default handler only logs. Keep it quiet: this connection is ours.
  connection->SetIOErrorHandler(base::DoNothing());
  return connection;
}

}  // namespace

bool X11DisplayOpens() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  return OpenDisplay() != nullptr;
}

std::optional<bool> X11HasXInput2() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  std::unique_ptr<x11::Connection> connection = OpenDisplay();
  if (!connection) {
    return std::nullopt;
  }
  return connection->xinput().present() &&
         connection->xinput_version() >=
             x11::Connection::ExtensionVersion(2, 0);
}

std::optional<bool> X11ProbeRawKeyEvents() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  std::unique_ptr<x11::Connection> connection = OpenDisplay();
  if (!connection) {
    return std::nullopt;
  }
  if (!connection->xinput().present() ||
      connection->xinput_version() < x11::Connection::ExtensionVersion(2, 0)) {
    return false;
  }
  const x11::Window root = connection->default_root();
  x11::Input::EventMask raw_keys{
      .deviceid = x11::Input::DeviceId::AllMaster,
      .mask = {x11::Input::XIEventMask::RawKeyPress}};
  const x11::Response<void> selected =
      connection->xinput().XISelectEvents(root, {raw_keys}).Sync();
  // Always clear: a zero-length mask removes this client's selection for
  // the device, whatever the first request did. Closing the connection
  // would also drop it; clearing first keeps the probe self-contained.
  x11::Input::EventMask cleared{.deviceid = x11::Input::DeviceId::AllMaster,
                                .mask = {}};
  const x11::Response<void> deselected =
      connection->xinput().XISelectEvents(root, {cleared}).Sync();
  return !selected.error && !deselected.error;
}

std::optional<base::ProcessId> X11ActiveWindowPid() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  std::unique_ptr<x11::Connection> connection = OpenDisplay();
  if (!connection) {
    return std::nullopt;
  }
  x11::Window active = x11::Window::None;
  if (!connection->GetPropertyAs(connection->default_root(),
                                 connection->GetAtom("_NET_ACTIVE_WINDOW"),
                                 &active) ||
      active == x11::Window::None) {
    return std::nullopt;
  }
  uint32_t pid = 0;
  if (!connection->GetPropertyAs(active, connection->GetAtom("_NET_WM_PID"),
                                 &pid) ||
      pid == 0 || pid > static_cast<uint32_t>(INT32_MAX)) {
    return std::nullopt;
  }
  return static_cast<base::ProcessId>(pid);
}

}  // namespace magican::os
