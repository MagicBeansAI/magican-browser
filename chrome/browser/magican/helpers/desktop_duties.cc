// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/desktop_duties.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "base/task/single_thread_task_runner.h"
#include "base/uuid.h"
#include "chrome/browser/magican/helpers/assist_bridge.h"
#include "chrome/browser/magican/helpers/assist_generate.h"
#include "content/public/browser/browser_task_traits.h"
#include "content/public/browser/browser_thread.h"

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
    assist_probe_.reset();
    pending.swap(requests_);
  }
  for (auto& request : pending) {
    if (request.reply) {
      std::move(request.reply).Run(Unavailable());
    }
  }
}

std::string DesktopDutyQueue::BeginAssistPresentation() {
  base::AutoLock lock(lock_);
  assist_presentation_ = base::Uuid::GenerateRandomV4().AsLowercaseString();
  assist_probe_.reset();
  assist_busy_ = false;
  return assist_presentation_;
}

bool DesktopDutyQueue::InstallAssistProbe(
    std::string_view presentation,
    std::optional<base::DictValue> probe) {
  base::AutoLock lock(lock_);
  if (!connected_ || assist_presentation_ != presentation) {
    return false;
  }
  assist_probe_ = std::move(probe);
  return true;
}

bool DesktopDutyQueue::IsAssistCurrent(std::string_view presentation) {
  base::AutoLock lock(lock_);
  return connected_ && assist_presentation_ == presentation &&
         assist_probe_.has_value();
}

std::optional<base::DictValue> DesktopDutyQueue::TakeAssistRequest(
    const Message& event) {
  const auto& body = event.payload;
  const auto* lease = body.FindString("lease");
  const auto* presentation = body.FindString("presentation");
  const auto* id = body.FindString("id");
  const auto* action = body.FindString("action");
  const auto* personality = body.FindString("personality");
  const auto* prompt = body.FindString("prompt");
  if (event.kind != Message::Kind::kEvent || event.name != kAssistGenerate ||
      body.size() != 6 || !lease || *lease != assist_lease_ || !presentation ||
      !id || !action || !personality || !prompt ||
      !MakeAssistGenerateEvent("invoke_contextual_assist_action", *lease,
                               *presentation, *id, *action, *personality,
                               *prompt)) {
    return std::nullopt;
  }
  base::AutoLock lock(lock_);
  if (!connected_ || assist_presentation_ != *presentation || !assist_probe_ ||
      assist_busy_) {
    return std::nullopt;
  }
  assist_busy_ = true;
  return assist_probe_->Clone();
}

void DesktopDutyQueue::FinishAssistRequest(std::string_view presentation) {
  base::AutoLock lock(lock_);
  if (assist_presentation_ == presentation) {
    assist_busy_ = false;
  }
}

void DesktopDutyQueue::DismissAssist(std::string_view presentation) {
  base::AutoLock lock(lock_);
  if (assist_presentation_ == presentation) {
    assist_presentation_.clear();
    assist_probe_.reset();
    assist_busy_ = false;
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

void DispatchDesktopAssistEvent(const Message& event, AssistRun run) {
  scoped_refptr<DesktopDutyQueue> queue;
  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    queue = registration.queue;
  }
  const auto* lease = event.payload.FindString("lease");
  const auto* presentation = event.payload.FindString("presentation");
  if (!queue || !lease || *lease != queue->SurfaceLease(true) ||
      !presentation) {
    return;
  }
  if (event.name == kAssistDismiss) {
    queue->DismissAssist(*presentation);
    return;
  }
  const auto* id = event.payload.FindString("id");
  if (!id || !base::Uuid::ParseLowercase(*id).is_valid()) {
    return;
  }
  auto complete = base::BindOnce([](scoped_refptr<DesktopDutyQueue> queue,
                                    std::string presentation, std::string id,
                                    bool started,
                                    std::optional<base::DictValue> result) {
    if (started) {
      queue->FinishAssistRequest(presentation);
    }
    auto payload = base::DictValue()
                       .Set("lease", queue->SurfaceLease(true))
                       .Set("presentation", presentation)
                       .Set("id", std::move(id));
    if (result && queue->IsAssistCurrent(presentation)) {
      payload.Set("result", std::move(*result));
    }
    Message check{Message::Kind::kRequest, 1, kAssistComplete, payload.Clone()};
    if (!Encode(check)) {
      payload.Remove("result");
    }
    queue->Push({kAssistComplete,
                 std::move(payload),
                 base::TimeTicks::Now() + base::Seconds(2),
                 {}});
  });
  auto probe = queue->TakeAssistRequest(event);
  if (!probe) {
    std::move(complete).Run(queue, *presentation, *id, false, std::nullopt);
    return;
  }
  content::GetUIThreadTaskRunner({})->PostTask(
      FROM_HERE,
      base::BindOnce(std::move(run), std::move(*probe),
                     *event.payload.FindString("action"),
                     *event.payload.FindString("personality"),
                     *event.payload.FindString("prompt"),
                     base::BindRepeating(&DesktopDutyQueue::IsAssistCurrent,
                                         queue, *presentation),
                     base::BindOnce(std::move(complete), queue, *presentation,
                                    *id, true)));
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
    if (assist_enabled) {
      const auto presentation = queue->BeginAssistPresentation();
      params.Set("assist_presentation", presentation);
      return content::GetUIThreadTaskRunner({})->PostTask(
          FROM_HERE,
          base::BindOnce(
              &ProbeAssistForPresentation,
              base::BindOnce(
                  [](scoped_refptr<DesktopDutyQueue> queue,
                     std::string presentation, base::DictValue params,
                     DesktopRouteCallback reply, base::TimeTicks deadline,
                     std::optional<base::DictValue> probe) {
                    const auto* body = params.FindDict("body");
                    const auto expected_tab =
                        body ? body->FindInt("tabId") : std::nullopt;
                    const auto* expected_url =
                        body ? body->FindString("url") : nullptr;
                    if (probe &&
                        (!expected_tab ||
                         expected_tab != probe->FindInt("tabId") ||
                         (expected_url &&
                          (!probe->FindString("tabUrl") ||
                           *probe->FindString("tabUrl") != *expected_url)))) {
                      probe.reset();
                    }
                    if (probe && body && body->FindString("state") &&
                        *body->FindString("state") == "page-context") {
                      probe->Set("assistState", "page-context");
                    }
                    if (base::TimeTicks::Now() >= deadline ||
                        !queue->InstallAssistProbe(presentation,
                                                   std::move(probe))) {
                      std::move(reply).Run(Unavailable());
                      return;
                    }
                    auto copy = base::SplitOnceCallback(std::move(reply));
                    if (!queue->Push({"desktop.assist_open", std::move(params),
                                      deadline, std::move(copy.first)})) {
                      std::move(copy.second).Run(Unavailable());
                    }
                  },
                  queue, presentation, std::move(params), std::move(reply),
                  base::TimeTicks::Now() + base::Seconds(3))));
    }
  }
  return queue->Push({std::move(command), std::move(params),
                      base::TimeTicks::Now() + base::Seconds(3),
                      std::move(reply)});
}

}  // namespace magican::helpers
