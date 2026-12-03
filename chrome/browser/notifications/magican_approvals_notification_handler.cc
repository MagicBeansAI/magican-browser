// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/notifications/magican_approvals_notification_handler.h"

#include <utility>

#include "base/no_destructor.h"

namespace {

base::RepeatingClosure& OpenCallback() {
  static base::NoDestructor<base::RepeatingClosure> callback;
  return *callback;
}

}  // namespace

MagicanApprovalsNotificationHandler::MagicanApprovalsNotificationHandler() =
    default;
MagicanApprovalsNotificationHandler::~MagicanApprovalsNotificationHandler() =
    default;

// static
void MagicanApprovalsNotificationHandler::SetOpenCallback(
    base::RepeatingClosure open) {
  OpenCallback() = std::move(open);
}

void MagicanApprovalsNotificationHandler::OnClick(
    Profile* profile,
    const GURL& origin,
    const std::string& notification_id,
    const std::optional<int>& action_index,
    const std::optional<std::u16string>& reply,
    base::OnceClosure completed_closure) {
  if (OpenCallback()) {
    OpenCallback().Run();
  }
  std::move(completed_closure).Run();
}
