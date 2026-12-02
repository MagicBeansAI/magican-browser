// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/desktop_duties.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "base/task/single_thread_task_runner.h"
#include "base/uuid.h"

namespace magican::helpers {
namespace {

struct Registration {
  base::Lock lock;
  scoped_refptr<DesktopDutyQueue> queue GUARDED_BY(lock);
  ScreenCaptureStager stager GUARDED_BY(lock);
  OpenDesktopPath open GUARDED_BY(lock);
  PublishPendingApprovalCount count GUARDED_BY(lock);
  scoped_refptr<base::SingleThreadTaskRunner> ui GUARDED_BY(lock);
};

Registration& GetRegistration() {
  static base::NoDestructor<Registration> registration;
  return *registration;
}

DesktopRouteReply Unavailable() {
  return {503, base::DictValue().Set("error", "desktop_helper_unavailable")};
}

}  // namespace

DesktopDutyQueue::DesktopDutyQueue(std::string orb_lease,
                                   std::string notify_lease)
    : draw_lease_(base::Uuid::GenerateRandomV4().AsLowercaseString()),
      assist_lease_(base::Uuid::GenerateRandomV4().AsLowercaseString()),
      orb_lease_(std::move(orb_lease)),
      notify_lease_(std::move(notify_lease)) {}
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
  scoped_refptr<base::SingleThreadTaskRunner> ui;
  PublishPendingApprovalCount counter;
  {
    base::AutoLock lock(registration.lock);
    if (!queue && registration.queue &&
        !registration.queue->ShellLease(/*notify=*/true).empty()) {
      ui = registration.ui;
      counter = registration.count;
    }
    registration.queue = std::move(queue);
  }
  if (ui && counter) {
    ui->PostTask(FROM_HERE,
                 base::BindOnce(base::IgnoreResult(std::move(counter)), 0));
  }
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

void RegisterDesktopShell(OpenDesktopPath open,
                          PublishPendingApprovalCount count) {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  registration.ui = base::SingleThreadTaskRunner::GetCurrentDefault();
  registration.open = std::move(open);
  registration.count = std::move(count);
}

void DispatchDesktopShellRequest(const base::DictValue& request) {
  const auto* verb = request.FindString("verb");
  const auto* label = request.FindString("label");
  const auto* lease = request.FindString("lease");
  const auto* id = request.FindString("id");
  if (!verb || !label || !lease || !id ||
      !base::Uuid::ParseLowercase(*lease).is_valid() ||
      !base::Uuid::ParseLowercase(*id).is_valid() ||
      (*label != "magician-notch-orb" && *label != "notify-overlay")) {
    return;
  }
  const auto* path = request.FindString("path");
  const auto count = request.FindInt("count");
  const bool open = *verb == "open" && path && path->size() <= 2048;
  const bool publish =
      *verb == "count" && *label == "notify-overlay" && count && *count >= 0;
  if (!open && !publish) {
    return;
  }
  scoped_refptr<DesktopDutyQueue> queue;
  scoped_refptr<base::SingleThreadTaskRunner> ui;
  OpenDesktopPath opener;
  PublishPendingApprovalCount counter;
  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    queue = registration.queue;
    ui = registration.ui;
    opener = registration.open;
    counter = registration.count;
  }
  if (!queue || queue->ShellLease(*label == "notify-overlay") != *lease) {
    return;
  }
  auto complete = base::BindOnce(
      [](scoped_refptr<DesktopDutyQueue> queue, base::DictValue payload,
         bool ok) {
        payload.Set("ok", ok);
        queue->Push({"desktop.shell.complete",
                     std::move(payload),
                     base::TimeTicks::Now() + base::Seconds(2),
                     {}});
      },
      queue,
      base::DictValue()
          .Set("label", *label)
          .Set("lease", *lease)
          .Set("id", *id));
  if (!ui || (open && !opener) || (publish && !counter)) {
    std::move(complete).Run(false);
    return;
  }
  ui->PostTask(
      FROM_HERE,
      base::BindOnce(
          [](scoped_refptr<DesktopDutyQueue> queue, OpenDesktopPath opener,
             PublishPendingApprovalCount counter, std::string path, int count,
             bool open, base::OnceCallback<void(bool)> complete) {
            if (queue->connected()) {
              std::move(complete).Run(open ? opener.Run(path)
                                           : counter.Run(count));
            }
          },
          std::move(queue), std::move(opener), std::move(counter),
          open ? *path : std::string(), count.value_or(0), open,
          std::move(complete)));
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
