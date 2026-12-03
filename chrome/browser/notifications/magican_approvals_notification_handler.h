// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_NOTIFICATIONS_MAGICAN_APPROVALS_NOTIFICATION_HANDLER_H_
#define CHROME_BROWSER_NOTIFICATIONS_MAGICAN_APPROVALS_NOTIFICATION_HANDLER_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "chrome/browser/notifications/notification_handler.h"

class Profile;

// Handles the Magican waiting-approvals notification (P7-linux). Its click,
// on the body or the Open action, runs the callback the shell registered; a
// close needs nothing. Linux only.
class MagicanApprovalsNotificationHandler : public NotificationHandler {
 public:
  MagicanApprovalsNotificationHandler();
  ~MagicanApprovalsNotificationHandler() override;

  MagicanApprovalsNotificationHandler(
      const MagicanApprovalsNotificationHandler&) = delete;
  MagicanApprovalsNotificationHandler& operator=(
      const MagicanApprovalsNotificationHandler&) = delete;

  // The active shell's notification. Delayed actions must match both its
  // profile and its current notification ID. UI thread.
  static void SetOpenCallback(Profile& profile,
                              std::string notification_id,
                              base::RepeatingClosure open);
  static void ClearOpenCallback(Profile& profile,
                                std::string_view notification_id);

  // NotificationHandler:
  void OnClick(Profile* profile,
               const GURL& origin,
               const std::string& notification_id,
               const std::optional<int>& action_index,
               const std::optional<std::u16string>& reply,
               base::OnceClosure completed_closure) override;
};

#endif  // CHROME_BROWSER_NOTIFICATIONS_MAGICAN_APPROVALS_NOTIFICATION_HANDLER_H_
