// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_NOTIFICATIONS_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_NOTIFICATIONS_LINUX_H_

#include <stdint.h>

#include <string>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "chrome/browser/magican/os/notifications.h"

class Profile;

// The Linux Notifications (P7-linux L11,
// plans/work/out/design-C1impl-p7-linux.md §1): one desktop notification that
// says approvals are waiting, shown through Chromium's own
// NotificationDisplayService with its own type, MAGICAN_APPROVALS (the Linux
// system bridge does not take TRANSIENT). On Linux that reaches the
// freedesktop notification server over D-Bus, with an "Open" action when the
// server advertises actions, and falls back to Chromium's message centre when
// there is no server. Clicks reach `on_open` through
// MagicanApprovalsNotificationHandler. The positioned notify overlay and its click-through are not
// reproduced.
namespace magican::os {

// Prefix for each visible notification registration.
inline constexpr char kPendingApprovalsNotificationId[] =
    "magican-pending-approvals";

// Counts above this read as "999+", as the tray's tooltip does.
inline constexpr uint32_t kMaxNotifiedApprovals = 999;

// Pure, unit-tested. "1 approval is waiting", "3 approvals are waiting",
// "999+ approvals are waiting".
std::u16string PendingApprovalsText(uint32_t count);

// UI sequence only. Not for use after `profile` is destroyed: the owner
// resets this first.
class LinuxNotifications final : public Notifications {
 public:
  // `on_open` runs when the user clicks the notification or its Open action.
  LinuxNotifications(Profile* profile, base::RepeatingClosure on_open);
  LinuxNotifications(const LinuxNotifications&) = delete;
  LinuxNotifications& operator=(const LinuxNotifications&) = delete;
  ~LinuxNotifications() override;

  // Always kSupported: with no notification server Chromium's message centre
  // shows it instead.
  OsAvailability Availability() const override;
  // True shows (or replaces) the notification for the current count; false
  // closes it. Showing it with a zero count is refused.
  OsResult<void> SetVisible(bool visible) override;

  // The approvals the notification names. While it is showing, a change
  // replaces it in place (and a zero count closes it).
  void SetPendingCount(uint32_t count);

 private:
  void Show();
  void Close();

  const raw_ptr<Profile> profile_;
  const base::RepeatingClosure on_open_;
  std::string notification_id_;
  uint32_t count_ = 0;
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_NOTIFICATIONS_LINUX_H_
