// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/notifications_linux.h"

#include <string>
#include <utility>

#include "base/check.h"
#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "base/uuid.h"
#include "chrome/browser/notifications/magican_approvals_notification_handler.h"
#include "chrome/browser/notifications/notification_display_service.h"
#include "chrome/browser/notifications/notification_display_service_factory.h"
#include "chrome/browser/notifications/notification_handler.h"
#include "chrome/browser/profiles/profile.h"
#include "ui/base/models/image_model.h"
#include "ui/message_center/public/cpp/notification.h"
#include "ui/message_center/public/cpp/notifier_id.h"
#include "url/gurl.h"

namespace magican::os {

namespace {

constexpr char16_t kTitle[] = u"Magican";
constexpr char16_t kOpenButton[] = u"Open";
constexpr char kNotifierId[] = "magican";

}  // namespace

std::u16string PendingApprovalsText(uint32_t count) {
  if (count == 1) {
    return u"1 approval is waiting";
  }
  const std::u16string shown =
      count > kMaxNotifiedApprovals
          ? base::ASCIIToUTF16(std::to_string(kMaxNotifiedApprovals) + "+")
          : base::ASCIIToUTF16(std::to_string(count));
  return shown + u" approvals are waiting";
}

LinuxNotifications::LinuxNotifications(Profile* profile,
                                       base::RepeatingClosure on_open)
    : profile_(profile), on_open_(std::move(on_open)) {
  CHECK(profile_);
}

LinuxNotifications::~LinuxNotifications() {
  Close();
}

OsAvailability LinuxNotifications::Availability() const {
  return OsAvailability::kSupported;
}

OsResult<void> LinuxNotifications::SetVisible(bool visible) {
  if (!visible) {
    Close();
    return {};
  }
  if (count_ == 0) {
    return base::unexpected(OsFailure{OsError::kInvalidArgument, {}});
  }
  Show();
  return {};
}

void LinuxNotifications::SetPendingCount(uint32_t count) {
  count_ = count;
  if (count_ == 0) {
    Close();
  } else if (!notification_id_.empty()) {
    Show();
  }
}

void LinuxNotifications::Show() {
  NotificationDisplayService* service =
      NotificationDisplayServiceFactory::GetForProfile(profile_);
  if (!service) {
    return;
  }
  if (notification_id_.empty()) {
    notification_id_ = base::StrCat(
        {kPendingApprovalsNotificationId, "-",
         base::Uuid::GenerateRandomV4().AsLowercaseString()});
    MagicanApprovalsNotificationHandler::SetOpenCallback(
        *profile_, notification_id_, on_open_);
  }
  message_center::RichNotificationData rich;
  rich.buttons.emplace_back(std::u16string(kOpenButton));
  // Body and button both reach MagicanApprovalsNotificationHandler, which
  // runs `on_open_`. The type is the handler's own, because the Linux system
  // bridge declines TRANSIENT; Chromium's message centre takes it as a
  // fallback and routes clicks to the same handler.
  const message_center::Notification notification(
      message_center::NOTIFICATION_TYPE_SIMPLE, notification_id_,
      kTitle, PendingApprovalsText(count_), ui::ImageModel(),
      /*display_source=*/std::u16string(), GURL(),
      message_center::NotifierId(message_center::NotifierType::APPLICATION,
                                 kNotifierId),
      rich, /*delegate=*/nullptr);
  service->Display(NotificationHandler::Type::MAGICAN_APPROVALS, notification,
                   /*metadata=*/nullptr);
}

void LinuxNotifications::Close() {
  if (notification_id_.empty()) {
    return;
  }
  const std::string id = std::exchange(notification_id_, {});
  MagicanApprovalsNotificationHandler::ClearOpenCallback(*profile_, id);
  if (NotificationDisplayService* service =
          NotificationDisplayServiceFactory::GetForProfile(profile_)) {
    service->Close(NotificationHandler::Type::MAGICAN_APPROVALS, id);
  }
}

}  // namespace magican::os
