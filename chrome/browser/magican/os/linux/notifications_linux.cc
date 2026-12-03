// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/notifications_linux.h"

#include <optional>
#include <string>
#include <utility>

#include "base/check.h"
#include "base/functional/bind.h"
#include "base/memory/ref_counted.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/notifications/notification_display_service.h"
#include "chrome/browser/notifications/notification_display_service_factory.h"
#include "chrome/browser/notifications/notification_handler.h"
#include "chrome/browser/profiles/profile.h"
#include "ui/base/models/image_model.h"
#include "ui/message_center/public/cpp/notification.h"
#include "ui/message_center/public/cpp/notification_delegate.h"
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
  } else if (visible_) {
    Show();
  }
}

void LinuxNotifications::Show() {
  message_center::RichNotificationData rich;
  rich.buttons.emplace_back(std::u16string(kOpenButton));
  // Body and button both open the attention window. A transient notification
  // must carry its own delegate (NotificationDisplayServiceImpl::Display).
  auto delegate = base::MakeRefCounted<
      message_center::HandleNotificationClickDelegate>(
      base::BindRepeating(
          [](base::RepeatingClosure on_open, std::optional<int>) {
            on_open.Run();
          },
          on_open_));
  const message_center::Notification notification(
      message_center::NOTIFICATION_TYPE_SIMPLE, kPendingApprovalsNotificationId,
      kTitle, PendingApprovalsText(count_), ui::ImageModel(),
      /*display_source=*/std::u16string(), GURL(),
      message_center::NotifierId(message_center::NotifierType::APPLICATION,
                                 kNotifierId),
      rich, std::move(delegate));
  if (NotificationDisplayService* service =
          NotificationDisplayServiceFactory::GetForProfile(profile_)) {
    service->Display(NotificationHandler::Type::TRANSIENT, notification,
                     /*metadata=*/nullptr);
    visible_ = true;
  }
}

void LinuxNotifications::Close() {
  if (!visible_) {
    return;
  }
  visible_ = false;
  if (NotificationDisplayService* service =
          NotificationDisplayServiceFactory::GetForProfile(profile_)) {
    service->Close(NotificationHandler::Type::TRANSIENT,
                   kPendingApprovalsNotificationId);
  }
}

}  // namespace magican::os
