// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/input_linux.h"

#include <optional>

#include "base/no_destructor.h"
#include "chrome/browser/magican/os/linux/permission_rules_linux.h"
#include "chrome/browser/magican/os/linux/session_linux.h"
#include "chrome/browser/magican/os/linux/x11_session_linux.h"

namespace magican::os {

namespace {

class LinuxInputImpl final : public Input {
 public:
  OsAvailability Availability() const override {
    return CurrentDisplaySession() == DisplaySession::kWayland || InAppSandbox()
               ? OsAvailability::kUnsupported
               : OsAvailability::kSupported;
  }

  OsResult<PermissionGrant> ReadMonitoring() const override {
    return Read(/*probe=*/false);
  }

  OsResult<PermissionGrant> ProbeMonitoring() const override {
    return Read(/*probe=*/true);
  }

 private:
  OsResult<PermissionGrant> Read(bool probe) const {
    if (InAppSandbox()) {
      return Input::ReadMonitoring();
    }
    const DisplaySession session = CurrentDisplaySession();
    if (session != DisplaySession::kX11) {
      return InputMonitoringFor(session, std::nullopt);
    }
    return InputMonitoringFor(session,
                              probe ? X11ProbeRawKeyEvents() : X11HasXInput2());
  }
};

}  // namespace

const Input& LinuxInput() {
  static const base::NoDestructor<LinuxInputImpl> input;
  return *input;
}

}  // namespace magican::os
