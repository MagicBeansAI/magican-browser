// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/foreign_devtools_state.h"

#include <utility>

#include "base/check_op.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/task/sequenced_task_runner.h"

namespace magican::wheel {

ForeignDevToolsState::ForeignDevToolsState(content::WebContents* contents)
    : content::WebContentsUserData<ForeignDevToolsState>(*contents) {}

ForeignDevToolsState::~ForeignDevToolsState() = default;

base::ScopedClosureRunner ForeignDevToolsState::AddAttachment() {
  if (++attachments_ == 1) {
    ScheduleNotification();
  }
  return base::ScopedClosureRunner(base::BindOnce(
      &ForeignDevToolsState::RemoveAttachment, weak_factory_.GetWeakPtr()));
}

base::CallbackListSubscription ForeignDevToolsState::RegisterChangedCallback(
    base::RepeatingClosure callback) {
  return changed_.Add(std::move(callback));
}

void ForeignDevToolsState::RemoveAttachment() {
  CHECK_GT(attachments_, 0u);
  if (--attachments_ == 0) {
    ScheduleNotification();
  }
}

void ForeignDevToolsState::ScheduleNotification() {
  if (notification_scheduled_) {
    return;
  }
  // Client attach/detach callbacks run inside DevTools' session updates.
  // Deliver tab UI notifications outside those updates.
  notification_scheduled_ = true;
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&ForeignDevToolsState::Notify,
                                weak_factory_.GetWeakPtr()));
}

void ForeignDevToolsState::Notify() {
  notification_scheduled_ = false;
  changed_.Notify();
}

WEB_CONTENTS_USER_DATA_KEY_IMPL(ForeignDevToolsState);

}  // namespace magican::wheel
