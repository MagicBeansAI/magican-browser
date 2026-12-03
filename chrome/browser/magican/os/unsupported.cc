// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <utility>

#include "chrome/browser/magican/os/accessibility_control.h"
#include "chrome/browser/magican/os/capture.h"
#include "chrome/browser/magican/os/credential_store.h"
#include "chrome/browser/magican/os/input.h"
#include "chrome/browser/magican/os/local_data.h"
#include "chrome/browser/magican/os/login_item.h"
#include "chrome/browser/magican/os/notifications.h"
#include "chrome/browser/magican/os/permission_status.h"
#include "chrome/browser/magican/os/speech_audio.h"
#include "chrome/browser/magican/os/tray.h"

namespace magican::os {

OsAvailability AccessibilityControl::Availability() const {
  return OsAvailability::kUnsupported;
}

OsResult<PermissionGrant> AccessibilityControl::ReadTrust() const {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

OsResult<Command> AccessibilityControl::SharedDriverCommand() const {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

OsResult<Command> AccessibilityControl::EmbeddedDriverCommand(
    const base::FilePath&,
    const base::FilePath&,
    const base::FilePath&) const {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

OsResult<Command> AccessibilityControl::DriverProbeCommand(
    const base::FilePath&,
    DriverProbe,
    base::TimeDelta) const {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

ScreenCapture::ScreenCapture() = default;
ScreenCapture::ScreenCapture(ScreenCapture&&) = default;
ScreenCapture& ScreenCapture::operator=(ScreenCapture&&) = default;
ScreenCapture::~ScreenCapture() = default;

OsAvailability Capture::Availability() const {
  return OsAvailability::kUnsupported;
}

OsResult<Command> Capture::ScreenCommand(const base::FilePath&,
                                         std::optional<int>,
                                         std::string_view) const {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

void Capture::CaptureScreen(std::optional<int>,
                            std::string_view,
                            ScreenReply reply) const {
  std::move(reply).Run(base::unexpected(OsFailure{OsError::kUnsupported, {}}));
}

OsResult<base::ProcessId> Capture::FrontmostWindowOwner() const {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

void Capture::CaptureFrontWindow(base::ProcessId, WindowReply reply) const {
  std::move(reply).Run(base::unexpected(OsFailure{OsError::kUnsupported, {}}));
}

OsAvailability CredentialStore::Availability() const {
  return OsAvailability::kUnsupported;
}

OsResult<std::optional<std::string>> CredentialStore::Read(
    std::string_view,
    std::string_view) const {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

OsAvailability Input::Availability() const {
  return OsAvailability::kUnsupported;
}

OsResult<PermissionGrant> Input::ReadMonitoring() const {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

OsResult<PermissionGrant> Input::ProbeMonitoring() const {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

OsAvailability LocalData::Availability() const {
  return OsAvailability::kUnsupported;
}

OsResult<PermissionGrant> LocalData::MessagesAccess() const {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

OsResult<std::string> LocalData::QueryMessages(std::string_view,
                                               base::TimeDelta,
                                               int) const {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

OsAvailability LoginItem::Availability() const {
  return OsAvailability::kUnsupported;
}

OsResult<bool> LoginItem::Enabled() const {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

OsAvailability Notifications::Availability() const {
  return OsAvailability::kUnsupported;
}

OsResult<void> Notifications::SetVisible(bool) {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

OsAvailability PermissionStatus::Availability() const {
  return OsAvailability::kUnsupported;
}

OsResult<PermissionGrant> PermissionStatus::Read(PermissionKind) const {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

OsAvailability SpeechAudio::Availability() const {
  return OsAvailability::kUnsupported;
}

OsResult<base::FilePath> SpeechAudio::SpeechExecutable() const {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

OsResult<std::unique_ptr<SpeechAudio::VoiceRuntime>>
SpeechAudio::CreateVoiceRuntime() const {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

OsAvailability Tray::Availability() const {
  return OsAvailability::kUnsupported;
}

}  // namespace magican::os
