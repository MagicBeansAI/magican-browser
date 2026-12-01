// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/desktop_duties.h"

#include <utility>

#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "base/uuid.h"

namespace magican::helpers {
namespace {

struct Registration {
  base::Lock lock;
  scoped_refptr<DesktopDutyQueue> queue GUARDED_BY(lock);
  ScreenCaptureStager stager GUARDED_BY(lock);
};

Registration& GetRegistration() {
  static base::NoDestructor<Registration> registration;
  return *registration;
}

DesktopRouteReply Unavailable() {
  return {503, base::DictValue().Set("error", "desktop_helper_unavailable")};
}

}  // namespace

DesktopDutyQueue::DesktopDutyQueue()
    : draw_lease_(base::Uuid::GenerateRandomV4().AsLowercaseString()),
      assist_lease_(base::Uuid::GenerateRandomV4().AsLowercaseString()) {}
DesktopDutyQueue::~DesktopDutyQueue() = default;

bool DesktopDutyQueue::Push(DesktopRequest request) {
  base::AutoLock lock(lock_);
  const bool completion = request.reply.is_null();
  if (!connected_ || requests_.size() >= (completion ? 17u : 16u)) {
    return false;
  }
  if (completion) {
    requests_.push_front(std::move(request));
  } else {
    requests_.push_back(std::move(request));
  }
  return true;
}

std::optional<DesktopRequest> DesktopDutyQueue::Take() {
  base::AutoLock lock(lock_);
  if (requests_.empty()) {
    return std::nullopt;
  }
  auto request = std::move(requests_.front());
  requests_.pop_front();
  return request;
}

bool DesktopDutyQueue::connected() {
  base::AutoLock lock(lock_);
  return connected_;
}

void DesktopDutyQueue::Disconnect() {
  std::deque<DesktopRequest> pending;
  {
    base::AutoLock lock(lock_);
    connected_ = false;
    pending.swap(requests_);
  }
  for (auto& request : pending) {
    if (request.reply) {
      std::move(request.reply).Run(Unavailable());
    }
  }
}

void PublishDesktopDutyQueue(scoped_refptr<DesktopDutyQueue> queue) {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  registration.queue = std::move(queue);
}

void RegisterScreenCaptureStager(ScreenCaptureStager stager) {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  registration.stager = std::move(stager);
}

ScreenCaptureStager GetScreenCaptureStager() {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  return registration.stager;
}

bool IsDesktopHelperRoute(std::string_view method, std::string_view path) {
  return method == "POST" &&
         (path == "/host/overlay/draw" || path == "/host/overlay/status" ||
          path == "/host/contextual-assist/open");
}

bool DispatchDesktopHelperRoute(std::string_view method,
                                std::string_view path,
                                base::DictValue body,
                                bool assist_enabled,
                                const base::ListValue& excluded_apps,
                                DesktopRouteCallback reply) {
  if (method != "POST" || !reply) {
    return false;
  }
  std::string command;
  if (path == "/host/overlay/draw") {
    command = "desktop.draw";
  } else if (path == "/host/overlay/status") {
    command = "desktop.draw_status";
  } else if (path == "/host/contextual-assist/open") {
    command = "desktop.assist_open";
  } else {
    return false;
  }

  scoped_refptr<DesktopDutyQueue> queue;
  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    queue = registration.queue;
  }
  if (!queue) {
    return false;
  }

  base::DictValue params;
  params.Set("body", std::move(body));
  params.Set("lease", queue->SurfaceLease(command == "desktop.assist_open"));
  if (command == "desktop.assist_open") {
    params.Set("enabled", assist_enabled);
    params.Set("excluded_apps", excluded_apps.Clone());
  }
  return queue->Push({std::move(command), std::move(params),
                      base::TimeTicks::Now() + base::Seconds(3),
                      std::move(reply)});
}

}  // namespace magican::helpers
