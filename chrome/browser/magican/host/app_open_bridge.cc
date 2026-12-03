// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/app_open_bridge.h"

#include <utility>

#include "base/no_destructor.h"
#include "base/synchronization/lock.h"

namespace magican::host {
namespace {

// NoDestructor keeps the slot for the process. A bare function-local
// Lock trips -Wexit-time-destructors, and dropping the callback at exit
// can race a late accept-thread call.
struct HandlerSlot {
  base::Lock lock;
  OpenAppPathHandler handler GUARDED_BY(lock);
  PendingApprovalsHandler approvals GUARDED_BY(lock);
};

HandlerSlot& Slot() {
  static base::NoDestructor<HandlerSlot> slot;
  return *slot;
}

}  // namespace

void SetOpenAppPathHandler(OpenAppPathHandler handler) {
  OpenAppPathHandler replaced;
  HandlerSlot& slot = Slot();
  {
    base::AutoLock guard(slot.lock);
    replaced = std::move(slot.handler);
    slot.handler = std::move(handler);
  }
  // Drop the previous callback outside the lock. Its destructor may
  // re-enter this function.
  replaced.Reset();
}

AppOpenResult OpenRegisteredAppPath(std::string_view path) {
  OpenAppPathHandler handler;
  {
    HandlerSlot& slot = Slot();
    base::AutoLock guard(slot.lock);
    handler = slot.handler;
  }
  // Nothing registered: the stand-in posts nothing.
  if (!handler) {
    return AppOpenResult::kShellAbsent;
  }
  return handler.Run(path);
}

void SetPendingApprovalsHandler(PendingApprovalsHandler handler) {
  PendingApprovalsHandler replaced;
  HandlerSlot& slot = Slot();
  {
    base::AutoLock guard(slot.lock);
    replaced = std::move(slot.approvals);
    slot.approvals = std::move(handler);
  }
  replaced.Reset();
}

AppOpenResult ReportRegisteredPendingApprovals(unsigned int count) {
  PendingApprovalsHandler handler;
  {
    HandlerSlot& slot = Slot();
    base::AutoLock guard(slot.lock);
    handler = slot.approvals;
  }
  if (!handler) {
    return AppOpenResult::kShellAbsent;
  }
  return handler.Run(count);
}

}  // namespace magican::host
