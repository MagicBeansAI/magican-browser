// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/permission_status_linux.h"

#include <sys/socket.h>
#include <sys/un.h>

#include <memory>
#include <string>
#include <vector>

#include "base/containers/span.h"
#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/no_destructor.h"
#include "base/posix/eintr_wrapper.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/os/linux/accessibility_control_linux.h"
#include "chrome/browser/magican/os/linux/input_linux.h"
#include "chrome/browser/magican/os/linux/permission_rules_linux.h"
#include "chrome/browser/magican/os/linux/screencast_token_linux.h"
#include "chrome/browser/magican/os/linux/session_linux.h"
#include "chrome/browser/magican/os/linux/x11_session_linux.h"

namespace magican::os {

namespace {

// True when a local stream socket at `path` accepts a connection. The
// connection is closed at once; nothing is sent.
bool UnixSocketAnswers(const base::FilePath& path) {
  sockaddr_un address = {};
  address.sun_family = AF_UNIX;
  const std::string& value = path.value();
  if (value.empty() || value.size() >= sizeof(address.sun_path)) {
    return false;
  }
  base::span(address.sun_path).copy_prefix_from(base::span(value));
  base::ScopedFD fd(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
  if (!fd.is_valid()) {
    return false;
  }
  return HANDLE_EINTR(connect(fd.get(),
                              reinterpret_cast<const sockaddr*>(&address),
                              sizeof(address))) == 0;
}

PermissionGrant MicrophoneGrant() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  for (const base::FilePath& socket_path : AudioSocketCandidates(
           env->GetVar("XDG_RUNTIME_DIR"), env->GetVar("PULSE_SERVER"),
           env->GetVar("PIPEWIRE_REMOTE"))) {
    if (UnixSocketAnswers(socket_path)) {
      return PermissionGrant::kGranted;
    }
  }
  return PermissionGrant::kUnknown;
}

PermissionGrant ScreenRecordingGrant() {
  const DisplaySession session = CurrentDisplaySession();
  return ScreenRecordingGrantFor(
      session, session == DisplaySession::kX11 && X11DisplayOpens(),
      session == DisplaySession::kWayland &&
          LoadScreenCastRestoreToken().has_value());
}

class LinuxPermissionStatusImpl final : public PermissionStatus {
 public:
  OsAvailability Availability() const override {
    // Flatpak and Snap are out of P7's scope (design §4).
    return InAppSandbox() ? OsAvailability::kUnsupported
                          : OsAvailability::kSupported;
  }

  OsResult<PermissionGrant> Read(PermissionKind kind) const override {
    if (InAppSandbox()) {
      return PermissionStatus::Read(kind);
    }
    switch (kind) {
      case PermissionKind::kAccessibility:
        return LinuxAccessibilityControl().ReadTrust();
      case PermissionKind::kMicrophone:
        return MicrophoneGrant();
      case PermissionKind::kScreenRecording:
        return ScreenRecordingGrant();
      case PermissionKind::kInputMonitoring:
        return LinuxInput().ReadMonitoring();
      case PermissionKind::kFullDiskAccess:
      case PermissionKind::kSpeechRecognition:
      case PermissionKind::kMessagesAutomation:
        return base::unexpected(OsFailure{OsError::kUnsupported, {}});
    }
    return base::unexpected(OsFailure{OsError::kUnsupported, {}});
  }
};

}  // namespace

const PermissionStatus& LinuxPermissionStatus() {
  static const base::NoDestructor<LinuxPermissionStatusImpl> status;
  return *status;
}

}  // namespace magican::os
