// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/permission_request_linux.h"

#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/task/bind_post_task.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/os/linux/a11y_bus_linux.h"
#include "chrome/browser/magican/os/linux/capture_linux.h"
#include "chrome/browser/magican/os/linux/permission_status_linux.h"
#include "chrome/browser/magican/os/linux/private_bus_linux.h"
#include "chrome/browser/magican/os/linux/session_linux.h"
#include "dbus/message.h"
#include "dbus/object_path.h"

namespace magican::os {

namespace {

constexpr char kPropertiesInterface[] = "org.freedesktop.DBus.Properties";
// Setting the property may start at-spi-bus-launcher first.
constexpr base::TimeDelta kSetTimeout = base::Seconds(10);

// Runs on a blocking worker.
OsResult<PermissionGrant> EnableSessionAccessibility() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  std::unique_ptr<PrivateSessionBus> bus = PrivateSessionBus::Connect();
  if (!bus) {
    return base::unexpected(OsFailure{
        OsError::kUnavailable, "The desktop session bus is unavailable"});
  }
  // Unlike the quiet read, this may D-Bus-activate the a11y bus launcher:
  // the user asked for accessibility.
  auto call = std::make_unique<dbus::MethodCall>(kPropertiesInterface, "Set");
  dbus::MessageWriter writer(call.get());
  writer.AppendString(kA11yStatusInterface);
  writer.AppendString(kA11yEnabledProperty);
  writer.AppendVariantOfBool(true);
  BusCallOutcome outcome =
      bus->Call(kA11yBusName, dbus::ObjectPath(kA11yBusPath), std::move(call),
                kSetTimeout);
  if (!outcome.response) {
    return base::unexpected(OsFailure{
        OsError::kUnavailable, "Desktop accessibility could not be enabled"});
  }
  bus.reset();
  return ReadA11yTrust();
}

// Runs on a blocking worker.
OsResult<PermissionGrant> ReadStatus(PermissionKind kind) {
  return LinuxPermissionStatus().Read(kind);
}

void RunBlocking(base::OnceCallback<OsResult<PermissionGrant>()> work,
                 PermissionRequest::Reply reply) {
  // PrivateSessionBus waits on a WaitableEvent.
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_BLOCKING,
       base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      std::move(work), std::move(reply));
}

class LinuxPermissionRequestImpl final : public PermissionRequest {
 public:
  OsAvailability Availability() const override {
    return InAppSandbox() ? OsAvailability::kUnsupported
                          : OsAvailability::kSupported;
  }

  void Request(PermissionKind kind, Reply reply) override {
    if (InAppSandbox()) {
      PermissionRequest::Request(kind, std::move(reply));
      return;
    }
    switch (kind) {
      case PermissionKind::kAccessibility:
        RunBlocking(base::BindOnce(&EnableSessionAccessibility),
                    std::move(reply));
        return;
      case PermissionKind::kScreenRecording:
        if (CurrentDisplaySession() == DisplaySession::kWayland) {
          // The consent replies on its capture thread.
          RequestScreenCastConsent(
              base::BindPostTaskToCurrentDefault(std::move(reply)));
          return;
        }
        RunBlocking(base::BindOnce(&ReadStatus, kind), std::move(reply));
        return;
      case PermissionKind::kMicrophone:
        RunBlocking(base::BindOnce(&ReadStatus, kind), std::move(reply));
        return;
      case PermissionKind::kFullDiskAccess:
      case PermissionKind::kInputMonitoring:
      case PermissionKind::kSpeechRecognition:
      case PermissionKind::kMessagesAutomation:
        PermissionRequest::Request(kind, std::move(reply));
        return;
    }
    PermissionRequest::Request(kind, std::move(reply));
  }
};

}  // namespace

std::unique_ptr<PermissionRequest> CreateLinuxPermissionRequest() {
  return std::make_unique<LinuxPermissionRequestImpl>();
}

}  // namespace magican::os
