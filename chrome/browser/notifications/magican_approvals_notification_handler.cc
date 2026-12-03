// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/notifications/magican_approvals_notification_handler.h"

#include <utility>

#include "base/memory/raw_ptr.h"
#include "base/no_destructor.h"

namespace {

struct OpenRegistration {
  raw_ptr<Profile> profile = nullptr;
  std::string notification_id;
  base::RepeatingClosure callback;

  bool Matches(Profile* candidate, std::string_view id) const {
    return profile == candidate && notification_id == id;
  }
};

OpenRegistration& Registration() {
  static base::NoDestructor<OpenRegistration> registration;
  return *registration;
}

}  // namespace

MagicanApprovalsNotificationHandler::MagicanApprovalsNotificationHandler() =
    default;
MagicanApprovalsNotificationHandler::~MagicanApprovalsNotificationHandler() =
    default;

// static
void MagicanApprovalsNotificationHandler::SetOpenCallback(
    Profile& profile,
    std::string notification_id,
    base::RepeatingClosure open) {
  Registration() = {&profile, std::move(notification_id), std::move(open)};
}

// static
void MagicanApprovalsNotificationHandler::ClearOpenCallback(
    Profile& profile,
    std::string_view notification_id) {
  if (Registration().Matches(&profile, notification_id)) {
    Registration() = {};
  }
}

void MagicanApprovalsNotificationHandler::OnClick(
    Profile* profile,
    const GURL& origin,
    const std::string& notification_id,
    const std::optional<int>& action_index,
    const std::optional<std::u16string>& reply,
    base::OnceClosure completed_closure) {
  const auto& registration = Registration();
  if (registration.Matches(profile, notification_id) && registration.callback) {
    base::RepeatingClosure callback = registration.callback;
    callback.Run();
  }
  std::move(completed_closure).Run();
}
