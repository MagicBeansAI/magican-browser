// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/desktop_duties.h"

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <limits>
#include <utility>

#include "chrome/browser/magican/helpers/helper_appearance.h"

#include "base/check.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "chrome/browser/magican/common/automation_link.h"
#include "chrome/browser/magican/helpers/assist_bridge.h"
#include "chrome/browser/magican/helpers/assist_generate.h"
#include "chrome/browser/magican/helpers/assist_target.h"
#include "chrome/browser/magican/host/token_files.h"
#include "chrome/browser/magican/menus/contextual_assist_control.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/browser_task_traits.h"
#include "content/public/browser/browser_thread.h"

namespace magican::helpers {
namespace {

constexpr auto kDesktopRequestLimit = 16u;
constexpr size_t kAssistDraftDeltaLimit = 16'000;
constexpr char kAssistDraftDeltaEvent[] = "contextual-assist-draft-delta";

size_t AssistDeltaPrefixSize(std::string_view delta, size_t byte_limit) {
  size_t size = std::min(delta.size(), byte_limit);
  while (size > 0 && size < delta.size() &&
         (static_cast<unsigned char>(delta[size]) & 0xC0) == 0x80) {
    --size;
  }
  return size;
}

struct Registration {
  base::Lock lock;
  scoped_refptr<DesktopDutyQueue> queue GUARDED_BY(lock);
  scoped_refptr<DesktopDutyQueue> notch_queue GUARDED_BY(lock);
  ScreenCaptureStager stager GUARDED_BY(lock);
  FloorScreenAsk floor_screen_ask GUARDED_BY(lock);
  OpenDesktopPath open GUARDED_BY(lock);
  base::RepeatingCallback<void(std::optional<OrbComposerAnchor>)> open_composer
      GUARDED_BY(lock);
  AssistComposerOpener open_assist_composer GUARDED_BY(lock);
  bool composer_dictate GUARDED_BY(lock) = false;
  bool composer_voice_active GUARDED_BY(lock) = false;
  bool composer_speaking GUARDED_BY(lock) = false;
  std::string composer_resting_face GUARDED_BY(lock) = "chat";
  PublishPendingApprovalCount count GUARDED_BY(lock);
  PublishNotchCompletionBadge completion_badge GUARDED_BY(lock);
  scoped_refptr<DesktopDutyQueue> badge_owner GUARDED_BY(lock);
  bool badge_needs_you GUARDED_BY(lock) = false;
  uint64_t badge_revision GUARDED_BY(lock) = 0;
  uint64_t completion_badge_intent_revision GUARDED_BY(lock) = 0;
  uint64_t needs_you_badge_intent_revision GUARDED_BY(lock) = 0;
  base::TimeTicks badge_retired_at GUARDED_BY(lock);
  OpenDesktopPath open_live_work GUARDED_BY(lock);
  OpenDesktopOrbTool open_orb_tool GUARDED_BY(lock);
  scoped_refptr<DesktopDutyQueue> orb_tray_queue GUARDED_BY(lock);
  scoped_refptr<base::SingleThreadTaskRunner> ui GUARDED_BY(lock);
  std::optional<base::DictValue> appearance GUARDED_BY(lock);
  int appearance_revision GUARDED_BY(lock) = 0;
};

Registration& GetRegistration() {
  static base::NoDestructor<Registration> registration;
  return *registration;
}

uint64_t& BadgeIntentRevision(Registration& registration, bool needs_you)
    EXCLUSIVE_LOCKS_REQUIRED(registration.lock) {
  return needs_you ? registration.needs_you_badge_intent_revision
                   : registration.completion_badge_intent_revision;
}

DesktopRouteReply Unavailable() {
  return {503, base::DictValue().Set("error", "desktop_helper_unavailable")};
}

}  // namespace

DesktopDutyQueue::DesktopDutyQueue(std::string orb_lease,
                                   std::string notify_lease,
                                   std::string hud_lease)
    : draw_lease_(base::Uuid::GenerateRandomV4().AsLowercaseString()),
      assist_lease_(base::Uuid::GenerateRandomV4().AsLowercaseString()),
      hud_lease_(hud_lease.empty()
                     ? base::Uuid::GenerateRandomV4().AsLowercaseString()
                     : std::move(hud_lease)),
      orb_lease_(std::move(orb_lease)),
      notify_lease_(std::move(notify_lease)) {}
DesktopDutyQueue::~DesktopDutyQueue() = default;

void DesktopDutyQueue::SetOrbTrayStatus(const base::DictValue* snapshot,
                                        bool talk_ready,
                                        bool wake_owned,
                                        bool can_change_wake_preference) {
  base::AutoLock lock(lock_);
  orb_tray_status_.reset();
  const auto* status = snapshot ? snapshot->FindString("status") : nullptr;
  if (!connected_ || orb_lease_.empty() || !status || status->size() > 128) {
    return;
  }
  orb_tray_status_ = OrbTrayStatus{
      .lease = orb_lease_,
      .status = *status,
      .visible = snapshot->FindBool("visible").value_or(false),
      .visibility_locked =
          snapshot->FindBool("visibility_locked").value_or(false),
      .paused = snapshot->FindBool("paused").value_or(false),
      .armed = snapshot->FindBool("armed").value_or(false),
      .can_talk = talk_ready && snapshot->FindBool("can_talk").value_or(false),
      .can_pause =
          wake_owned && snapshot->FindBool("can_pause").value_or(false),
      .can_arm = can_change_wake_preference || wake_owned,
      .composer_anchor = std::nullopt};
  const auto x = snapshot->FindInt("anchor_x");
  const auto y = snapshot->FindInt("anchor_y");
  if (x && y && *x >= -32768 && *x <= 32768 && *y >= -32768 && *y <= 32768) {
    orb_tray_status_->composer_anchor = OrbComposerAnchor{*x, *y};
  }
}

std::optional<OrbTrayStatus> DesktopDutyQueue::ReadOrbTrayStatus() {
  base::AutoLock lock(lock_);
  return connected_ ? orb_tray_status_ : std::nullopt;
}

void DesktopDutyQueue::EnableScreenActions(std::string hud, std::string picker) {
  base::AutoLock lock(lock_);
  screen_hud_lease_ = std::move(hud);
  screen_picker_lease_ = std::move(picker);
}

void DesktopDutyQueue::SetLocalScreenCaptureReady(bool ready) {
  base::AutoLock lock(lock_);
  local_screen_capture_ready_ = ready;
}

bool DesktopDutyQueue::SupportsScreenAction(ScreenAction action) {
  base::AutoLock lock(lock_);
  if (!connected_ || screen_hud_lease_.empty()) {
    return false;
  }
  if (action == ScreenAction::kAsk || action == ScreenAction::kRegion) {
    return local_screen_capture_ready_ && !screen_picker_lease_.empty();
  }
  return true;
}

void DesktopDutyQueue::SetNotchEngineReader(NotchEngineReader reader) {
  base::AutoLock lock(lock_);
  notch_reader_ = std::move(reader);
}

void DesktopDutyQueue::SetNotchAuthority(
    base::RepeatingCallback<bool()> verify,
    base::RepeatingCallback<bool()> serving,
    PinNotchDeliveryFence fence) {
  base::AutoLock lock(lock_);
  notch_verify_ = std::move(verify);
  notch_serving_ = std::move(serving);
  pin_notch_fence_ = std::move(fence);
}

void DesktopDutyQueue::SetNotchScopeSettled(bool settled) {
  base::AutoLock lock(lock_);
  notch_scope_settled_ = settled;
}

bool DesktopDutyQueue::NotchScopeReady() {
  base::AutoLock lock(lock_);
  return connected_ && !notch_revoked_ && notch_scope_settled_ &&
         (!notch_serving_ || notch_serving_.Run());
}

bool DesktopDutyQueue::NotchRevoked() {
  base::AutoLock lock(lock_);
  return notch_revoked_;
}

NotchDeliveryFence DesktopDutyQueue::PinNotchDelivery() {
  if (!NotchScopeReady()) {
    return {};
  }
  base::RepeatingCallback<bool()> verify;
  PinNotchDeliveryFence pin;
  {
    base::AutoLock lock(lock_);
    verify = notch_verify_;
    pin = pin_notch_fence_;
  }
  auto fence = pin ? pin.Run() : base::BindRepeating([] { return true; });
  if (!fence) {
    return {};
  }
  if (verify && !verify.Run()) {
    base::AutoLock lock(lock_);
    notch_revoked_ = true;
    return {};
  }
  return NotchScopeReady() && fence.Run() ? std::move(fence)
                                          : NotchDeliveryFence();
}

NotchDeliveryFence DesktopDutyQueue::PinNotchBadgeDelivery() {
  base::RepeatingCallback<bool()> verify;
  PinNotchDeliveryFence pin;
  {
    base::AutoLock lock(lock_);
    if (!connected_ || notch_revoked_ || (notch_serving_ && !notch_serving_.Run())) return {};
    verify = notch_verify_;
    pin = pin_notch_fence_;
  }
  auto fence = pin ? pin.Run() : base::BindRepeating([] { return true; });
  if (!fence || (verify && !verify.Run()) || !fence.Run()) return {};
  {
    base::AutoLock lock(lock_);
    if (!connected_ || notch_revoked_ || (notch_serving_ && !notch_serving_.Run())) return {};
  }
  return fence;
}

bool DesktopDutyQueue::AuthorizeNotchDelivery() {
  return !!PinNotchDelivery();
}

NotchEngineReader DesktopDutyQueue::BeginNotchRead() {
  base::AutoLock lock(lock_);
  if (!connected_ || notch_revoked_ || !notch_scope_settled_ ||
      !notch_reader_ || notch_reads_ >= 3) {
    return {};
  }
  ++notch_reads_;
  return notch_reader_;
}

void DesktopDutyQueue::EndNotchRead() {
  base::AutoLock lock(lock_);
  --notch_reads_;
}

std::string DesktopDutyQueue::ScreenLease(bool picker) {
  base::AutoLock lock(lock_);
  if (!connected_) {
    return {};
  }
  return picker ? screen_picker_lease_ : screen_hud_lease_;
}

bool DesktopDutyQueue::BeginScreenAction() {
  base::AutoLock lock(lock_);
  if (!connected_ || screen_busy_ || screen_hud_lease_.empty()) {
    return false;
  }
  screen_busy_ = true;
  return true;
}

void DesktopDutyQueue::EndScreenAction() {
  base::AutoLock lock(lock_);
  screen_busy_ = false;
}

bool DesktopDutyQueue::Push(DesktopRequest request) {
  base::AutoLock lock(lock_);
  const bool completion =
      request.reply.is_null() || request.method == kAssistComplete;
  const auto limit =
      completion ? kDesktopRequestLimit + 1 : kDesktopRequestLimit;
  if (!connected_ || requests_.size() >= limit) {
    return false;
  }
  if (completion) {
    // A completion is taken before work that has not started. Two completions
    // keep the order they finished, so the earlier result is not hidden
    // behind the later one.
    auto pending = requests_.begin();
    while (pending != requests_.end() &&
           (pending->reply.is_null() || pending->method == kAssistComplete)) {
      ++pending;
    }
    requests_.insert(pending, std::move(request));
  } else {
    requests_.push_back(std::move(request));
  }
  return true;
}

bool DesktopDutyQueue::PushBrowserAssist(base::DictValue params,
                                        base::DictValue probe,
                                        base::OnceClosure publish_document,
                                        base::TimeTicks deadline,
                                        DesktopRouteCallback reply) {
  base::AutoLock lock(lock_);
  if (!connected_ || requests_.size() >= kDesktopRequestLimit ||
      base::TimeTicks::Now() >= deadline) {
    return false;
  }
  const auto* menu = params.FindDict("body");
  const auto* app = menu ? menu->FindString("app") : nullptr;
  const auto* state = menu ? menu->FindString("state") : nullptr;
  const auto* excluded_apps = params.FindList("excluded_apps");
  if (!probe.empty() && app && state && *state != "secure" && excluded_apps &&
      std::ranges::any_of(*excluded_apps, [&](const base::Value& entry) {
        return entry.is_string() &&
               base::EqualsCaseInsensitiveASCII(entry.GetString(), *app);
      })) {
    // The explicit menu can summon the Composer without giving the helper or
    // the acknowledged presentation access to the excluded browser context.
    params.Set("body", base::DictValue());
    params.Set("excluded_app_handoff", true);
    probe = base::DictValue();
    publish_document = base::DoNothing();
  }
  StagedBrowserAssist candidate{
      base::Uuid::GenerateRandomV4().AsLowercaseString(), std::move(probe),
      std::move(publish_document)};
  params.Set("assist_presentation", candidate.presentation);
  requests_.push_back({"desktop.assist_open", std::move(params), deadline,
                       std::move(reply), std::move(candidate)});
  return true;
}

void DesktopDutyQueue::OnBrowserAssistReply(StagedBrowserAssist candidate,
                                           DesktopRouteCallback reply,
                                           DesktopRouteReply result) {
  bool publish = false;
  if (result.status == 200 && result.body.FindBool("ok").value_or(false) &&
      !result.body.FindBool("deferred").value_or(false)) {
    base::AutoLock lock(lock_);
    // The queue deadline gates dispatch. A matching success means the
    // helper has already replaced the visible presentation.
    if (!connected_) {
      result = Unavailable();
    } else {
      assist_presentation_ = std::move(candidate.presentation);
      assist_probe_ = std::move(candidate.probe);
      assist_busy_ = false;
      publish = true;
    }
  }
  if (publish) {
    // The supervisor handles this reply before later Generate events. Post
    // publication to the same UI sequence that will run those events.
    std::move(candidate.publish_document).Run();
  }
  std::move(reply).Run(std::move(result));
}

std::optional<DesktopRequest> DesktopDutyQueue::Take() {
  base::AutoLock lock(lock_);
  if (requests_.empty()) {
    return std::nullopt;
  }
  auto request = std::move(requests_.front());
  requests_.pop_front();
  if (request.browser_assist) {
    // Bind the queue after popping the request to avoid a reference cycle.
    request.reply = base::BindOnce(
        &DesktopDutyQueue::OnBrowserAssistReply, base::WrapRefCounted(this),
        std::move(*request.browser_assist), std::move(request.reply));
    request.browser_assist.reset();
  }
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
  assist_delta_bytes_ = 0;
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

std::optional<base::DictValue> DesktopDutyQueue::CurrentAssistProbe(
    std::string_view presentation) {
  base::AutoLock lock(lock_);
  if (!connected_ || presentation.empty() ||
      assist_presentation_ != presentation || !assist_probe_) {
    return std::nullopt;
  }
  return assist_probe_->Clone();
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
  if (const auto* state = assist_probe_->FindString("state");
      state && *state == "secure") {
    return std::nullopt;
  }
  // Drop any unsent deltas from the previous action before a new action can
  // make the renderer's pending flag true again.
  std::erase_if(requests_, [&](const DesktopRequest& request) {
    const auto* event = request.body.FindString("event");
    const auto* payload = request.body.FindDict("payload");
    const auto* queued_presentation =
        payload ? payload->FindString("presentation_id") : nullptr;
    return request.method == "surface.event" && event &&
           *event == kAssistDraftDeltaEvent && queued_presentation &&
           *queued_presentation == *presentation;
  });
  assist_delta_bytes_ = 0;
  assist_busy_ = true;
  return assist_probe_->Clone();
}

bool DesktopDutyQueue::PublishAssistDraftDelta(
    std::string_view presentation,
    std::string_view chat_turn_id,
    std::string_view delta) {
  if (chat_turn_id.empty() || delta.empty()) {
    return true;
  }
  base::AutoLock lock(lock_);
  if (!connected_ || assist_presentation_ != presentation || !assist_probe_ ||
      !assist_busy_) {
    return false;
  }
  const size_t remaining = kAssistDraftDeltaLimit -
                           std::min(assist_delta_bytes_,
                                    kAssistDraftDeltaLimit);
  const std::string_view accepted =
      delta.substr(0, AssistDeltaPrefixSize(delta, remaining));
  if (accepted.empty()) {
    return true;
  }
  for (auto it = requests_.rbegin(); it != requests_.rend(); ++it) {
    if (it->method != "surface.event" ||
        it->body.FindString("event") == nullptr ||
        *it->body.FindString("event") != kAssistDraftDeltaEvent) {
      continue;
    }
    base::DictValue* payload = it->body.FindDict("payload");
    if (!payload || payload->FindString("presentation_id") == nullptr ||
        *payload->FindString("presentation_id") != presentation ||
        payload->FindString("chat_turn_id") == nullptr ||
        *payload->FindString("chat_turn_id") != chat_turn_id) {
      continue;
    }
    std::string* queued_delta = payload->FindString("delta");
    if (!queued_delta) {
      return false;
    }
    queued_delta->append(accepted);
    assist_delta_bytes_ += accepted.size();
    return true;
  }
  if (requests_.size() >= kDesktopRequestLimit + 1) {
    return false;
  }
  auto payload = base::DictValue()
                     .Set("presentation_id", presentation)
                     .Set("chat_turn_id", chat_turn_id)
                     .Set("delta", accepted);
  auto body = base::DictValue()
                  .Set("label", "contextual-assist")
                  .Set("lease", assist_lease_)
                  .Set("event", kAssistDraftDeltaEvent)
                  .Set("payload", std::move(payload));
  requests_.push_back({"surface.event", std::move(body),
                       base::TimeTicks::Now() + base::Seconds(30), {}});
  assist_delta_bytes_ += accepted.size();
  return true;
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
    assist_delta_bytes_ = 0;
    std::erase_if(requests_, [&](const DesktopRequest& request) {
      const auto* event = request.body.FindString("event");
      const auto* payload = request.body.FindDict("payload");
      const auto* queued_presentation =
          payload ? payload->FindString("presentation_id") : nullptr;
      return request.method == "surface.event" && event &&
             *event == kAssistDraftDeltaEvent && queued_presentation &&
             *queued_presentation == presentation;
    });
  }
}

namespace {

void PublishSurfaceDutyQueue(scoped_refptr<DesktopDutyQueue> queue,
                             bool notch_only) {
  auto& registration = GetRegistration();
  scoped_refptr<base::SingleThreadTaskRunner> ui;
  PublishPendingApprovalCount counter;
  PublishNotchCompletionBadge badge;
  bool clear_needs_you = false;
  uint64_t clear_revision = 0;
  {
    base::AutoLock lock(registration.lock);
    auto& current = notch_only ? registration.notch_queue : registration.queue;
    const auto& other = notch_only ? registration.queue : registration.notch_queue;
    if (current && current != queue && other != current && registration.badge_owner == current) {
      ui = registration.ui;
      badge = registration.completion_badge;
      clear_needs_you = registration.badge_needs_you;
      registration.badge_owner = nullptr;
      registration.badge_needs_you = false;
      clear_revision = ++registration.badge_revision;
      ++BadgeIntentRevision(registration, clear_needs_you);
    }
    if (!queue && current && !current->ShellLease(/*notify=*/true).empty()) {
      ui = registration.ui;
      counter = registration.count;
    }
    current = std::move(queue);
  }
  if (ui && counter) {
    ui->PostTask(FROM_HERE,
                 base::BindOnce(base::IgnoreResult(std::move(counter)), 0));
  }
  if (ui && badge && clear_revision) {
    ui->PostTask(FROM_HERE, base::BindOnce(
        [](uint64_t revision, PublishNotchCompletionBadge badge,
           bool needs_you) {
          auto& registration = GetRegistration();
          {
            base::AutoLock lock(registration.lock);
            if (registration.badge_revision != revision || registration.badge_owner) return;
          }
          badge.Run(false, needs_you);
        }, clear_revision, std::move(badge), clear_needs_you));
  }
}

scoped_refptr<DesktopDutyQueue> FindShellLease(const Registration& registration,
                                               std::string_view lease,
                                               bool notify)
    EXCLUSIVE_LOCKS_REQUIRED(registration.lock) {
  if (registration.queue && registration.queue->ShellLease(notify) == lease) {
    return registration.queue;
  }
  if (registration.notch_queue &&
      registration.notch_queue->ShellLease(notify) == lease) {
    return registration.notch_queue;
  }
  return nullptr;
}

}  // namespace

void PublishDesktopDutyQueue(scoped_refptr<DesktopDutyQueue> queue) {
  PublishSurfaceDutyQueue(std::move(queue), /*notch_only=*/false);
}

void PublishNotchDutyQueue(scoped_refptr<DesktopDutyQueue> queue) {
  PublishSurfaceDutyQueue(std::move(queue), /*notch_only=*/true);
}

bool IsCurrentDrawSurfaceLease(std::string_view lease) {
  scoped_refptr<DesktopDutyQueue> queue;
  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    queue = registration.queue;
  }
  return queue && queue->connected() &&
         queue->SurfaceLease(/*assist=*/false) == lease;
}

bool QueueHelperAppearance(std::string name,
                           base::flat_map<std::string, std::string> tokens,
                           std::string motion) {
  if (!HelperAppearanceName(name) || !HelperAppearanceMotion(motion) ||
      tokens.empty() || tokens.size() > 64) {
    return false;
  }
  base::DictValue token_dict;
  for (const auto& [key, value] : tokens) {
    if (!HelperAppearanceTokenKey(key) || !HelperAppearanceTokenValue(value)) {
      return false;
    }
    token_dict.Set(key, value);
  }
  base::DictValue body;
  body.Set("name", std::move(name));
  body.Set("tokens", std::move(token_dict));
  body.Set("motion", std::move(motion));

  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    if (registration.appearance_revision == std::numeric_limits<int>::max()) {
      return false;
    }
    const int revision = registration.appearance_revision + 1;
    body.Set("revision", revision);
    registration.appearance = body.Clone();
    registration.appearance_revision = revision;
  }
  return true;
}

std::optional<base::DictValue> RememberedHelperAppearance() {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  if (!registration.appearance) {
    return std::nullopt;
  }
  return registration.appearance->Clone();
}

int RememberedHelperAppearanceRevision() {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  return registration.appearance_revision;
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

namespace {

scoped_refptr<DesktopDutyQueue> ScreenQueue() {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  return registration.queue;
}

bool EnqueueScreenAction(
    DesktopDutyQueue &queue, ScreenAction action,
    base::RepeatingCallback<bool()> authorize = {},
    std::optional<ScreenCaptureScope> scope = std::nullopt) {
  return queue.Push({
      .method = "screen.capture.action",
      .body = base::DictValue().Set("action", static_cast<int>(action)),
      .expires = base::TimeTicks::Now() + base::Seconds(2),
      .reply = base::BindOnce([](DesktopRouteReply) {}),
      .authorize_screen_capture = std::move(authorize),
      .screen_capture_scope = std::move(scope),
  });
}

}  // namespace

void RegisterFloorScreenAsk(FloorScreenAsk offer) {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  registration.floor_screen_ask = std::move(offer);
}

bool TriggerDesktopScreenAction(ScreenAction action) {
  if (action == ScreenAction::kAsk || action == ScreenAction::kRegion) {
    FloorScreenAsk offer;
    {
      auto& registration = GetRegistration();
      base::AutoLock lock(registration.lock);
      offer = registration.floor_screen_ask;
    }
    if (offer) {
      if (const auto accepted = offer.Run(action); accepted.has_value()) {
        return *accepted;
      }
    }
  }
  const auto queue = ScreenQueue();
  return queue && queue->SupportsScreenAction(action) &&
         EnqueueScreenAction(*queue, action);
}

bool TriggerScopedDesktopRegion(ScreenCaptureScope scope,
                                base::RepeatingCallback<bool()> is_current) {
  const auto queue = ScreenQueue();
  return is_current && queue &&
         queue->SupportsScreenAction(ScreenAction::kRegion) &&
         EnqueueScreenAction(*queue, ScreenAction::kRegion,
                             std::move(is_current), std::move(scope));
}

bool RequestDesktopScreenPreview(ScreenPreview preview,
                                 base::RepeatingCallback<bool()> is_current,
                                 DesktopRouteCallback reply) {
  const ScreenAction action = preview == ScreenPreview::kRegion
                                  ? ScreenAction::kRegion
                                  : ScreenAction::kAsk;
  const auto queue = ScreenQueue();
  return is_current && reply && queue && queue->SupportsScreenAction(action) &&
         queue->Push({.method = "screen.capture.preview",
                      .body = base::DictValue().Set("action",
                                                  static_cast<int>(action)),
                      .expires = base::TimeTicks::Now() + base::Seconds(2),
                      .reply = std::move(reply),
                      .authorize_screen_capture = std::move(is_current)});
}

bool DesktopScreenActionAvailable(ScreenAction action) {
  const auto queue = ScreenQueue();
  return queue && queue->SupportsScreenAction(action);
}

namespace {

scoped_refptr<DesktopDutyQueue> OrbTrayQueue() {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  return registration.orb_tray_queue;
}

}  // namespace

void PublishOrbTrayQueue(scoped_refptr<DesktopDutyQueue> queue) {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  registration.orb_tray_queue = std::move(queue);
}

std::optional<OrbTrayStatus> GetOrbTrayStatus() {
  auto queue = OrbTrayQueue();
  return queue ? queue->ReadOrbTrayStatus() : std::nullopt;
}

void RegisterDesktopComposer(
    base::RepeatingCallback<void(std::optional<OrbComposerAnchor>)> open) {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  registration.open_composer = std::move(open);
  registration.composer_dictate = false;
  registration.composer_voice_active = false;
  registration.composer_speaking = false;
  registration.composer_resting_face = "chat";
}

void RegisterAssistComposer(AssistComposerOpener open) {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  registration.open_assist_composer = std::move(open);
}

void OpenAssistComposer(const base::FilePath& profile_path,
                        AssistValidity current,
                        base::OnceCallback<void(bool)> reply) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  AssistComposerOpener open;
  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    open = registration.open_assist_composer;
  }
  if (!open || !current.Run()) {
    std::move(reply).Run(false);
    return;
  }
  open.Run(profile_path, std::move(current), std::move(reply));
}

base::DictValue OrbComposerPresentation() {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  return base::DictValue()
      .Set("enabled", static_cast<bool>(registration.open_composer))
      .Set("dictate", registration.composer_dictate)
      .Set("active", registration.composer_voice_active)
      .Set("speaking", registration.composer_speaking)
      .Set("resting_face", registration.composer_resting_face);
}

void DispatchDesktopComposerVoice(const base::DictValue& request) {
  const auto* lease = request.FindString("lease");
  const auto x = request.FindInt("anchor_x");
  const auto y = request.FindInt("anchor_y");
  if (request.size() != 3 || !lease || !x || !y || *x < -32768 || *x > 32768 ||
      *y < -32768 || *y > 32768) {
    return;
  }
  const auto queue = OrbTrayQueue();
  if (!queue || queue->ShellLease(false) != *lease) {
    return;
  }
  scoped_refptr<base::SingleThreadTaskRunner> ui;
  base::RepeatingCallback<void(std::optional<OrbComposerAnchor>)> open;
  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    ui = registration.ui;
    open = registration.open_composer;
  }
  if (!ui || !open) {
    return;
  }
  ui->PostTask(FROM_HERE,
               base::BindOnce(
                   [](scoped_refptr<DesktopDutyQueue> queue,
                      base::RepeatingCallback<void(
                          std::optional<OrbComposerAnchor>)> open,
                      OrbComposerAnchor anchor, base::TimeTicks expires) {
                     if (base::TimeTicks::Now() >= expires ||
                         OrbTrayQueue() != queue || !queue->connected()) {
                       return;
                     }
                     {
                       auto& registration = GetRegistration();
                       base::AutoLock lock(registration.lock);
                       if (registration.open_composer != open) {
                         return;
                       }
                     }
                     open.Run(anchor);
                   },
                   queue, std::move(open), OrbComposerAnchor{*x, *y},
                   base::TimeTicks::Now() + base::Seconds(2)));
}

void ToggleDesktopComposerVoice() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  base::RepeatingCallback<void(std::optional<OrbComposerAnchor>)> open;
  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    open = registration.open_composer;
  }
  if (open) {
    open.Run(std::nullopt);
  }
}

void SetOrbComposerVoice(bool dictate,
                         bool active,
                         bool speaking,
                         std::string_view resting_face) {
  auto& registration = GetRegistration();
  {
    base::AutoLock lock(registration.lock);
    if (!registration.open_composer) {
      return;
    }
    if (registration.composer_dictate == dictate &&
        registration.composer_voice_active == active &&
        registration.composer_speaking == speaking &&
        registration.composer_resting_face == resting_face) {
      return;
    }
    registration.composer_dictate = dictate;
    registration.composer_voice_active = active;
    registration.composer_speaking = speaking;
    registration.composer_resting_face = resting_face;
  }
  if (const auto queue = OrbTrayQueue(); queue && queue->connected()) {
    queue->Push({"surface.orb.composer",
                 base::DictValue()
                     .Set("label", "magician-notch-orb")
                     .Set("lease", queue->ShellLease(false)),
                 base::TimeTicks::Now() + base::Seconds(2),
                 {}});
  }
}

bool TriggerOrbTrayAction(OrbTrayAction action,
                          std::string_view rendered_lease,
                          bool expected) {
  auto queue = OrbTrayQueue();
  auto status = queue ? queue->ReadOrbTrayStatus() : std::nullopt;
  if (!status || status->lease != rendered_lease) {
    return false;
  }
  const char* command = nullptr;
  switch (action) {
    case OrbTrayAction::kToggleVisibility:
      command = !status->visibility_locked && status->visible == expected
                    ? "toggle"
                    : nullptr;
      break;
    case OrbTrayAction::kTalk:
      command = status->can_talk ? "talk" : nullptr;
      break;
    case OrbTrayAction::kPauseOrResume:
      command =
          status->can_pause && status->paused == expected ? "pause" : nullptr;
      break;
    case OrbTrayAction::kArmOrRest:
      command = status->can_arm && status->armed == expected ? "arm" : nullptr;
      break;
  }
  return command && queue->Push({"surface.orb.tray",
                                 base::DictValue()
                                     .Set("label", "magician-notch-orb")
                                     .Set("lease", queue->ShellLease(false))
                                     .Set("command", command)
                                     .Set("expected", expected),
                                 base::TimeTicks::Now() + base::Seconds(2),
                                 {}});
}

bool DesktopScreenActionsAvailable() {
  const auto queue = ScreenQueue();
  return queue && !queue->ScreenLease(false).empty();
}

void RegisterDesktopShell(OpenDesktopPath open,
                          PublishPendingApprovalCount count,
                          OpenDesktopPath open_live_work,
                          OpenDesktopOrbTool open_orb_tool) {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  registration.ui = base::SingleThreadTaskRunner::GetCurrentDefault();
  registration.open = std::move(open);
  registration.open_live_work = std::move(open_live_work);
  registration.open_orb_tool = std::move(open_orb_tool);
  registration.count = std::move(count);
}

void RegisterNotchCompletionBadge(PublishNotchCompletionBadge publish) {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  registration.completion_badge = std::move(publish);
  if (!registration.completion_badge) {
    registration.badge_owner = nullptr;
    registration.badge_needs_you = false;
    registration.badge_retired_at = base::TimeTicks();
    ++registration.badge_revision;
    ++registration.completion_badge_intent_revision;
    ++registration.needs_you_badge_intent_revision;
  }
}

void RetireNotchCompletionBadge() {
  auto& registration = GetRegistration();
  base::AutoLock lock(registration.lock);
  registration.badge_owner = nullptr;
  registration.badge_needs_you = false;
  registration.badge_retired_at = base::TimeTicks::Now();
  ++registration.badge_revision;
  ++registration.completion_badge_intent_revision;
  ++registration.needs_you_badge_intent_revision;
}

void ApplyNotchCompletionBadge(scoped_refptr<DesktopDutyQueue> queue,
                               std::string lease,
                               PublishNotchCompletionBadge badge,
                               NotchDeliveryFence authority,
                               base::TimeTicks expires,
                               bool visible,
                               bool needs_you,
                               uint64_t intent,
                               base::TimeTicks started) {
  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    if (FindShellLease(registration, lease, /*notify=*/false) != queue ||
        BadgeIntentRevision(registration, needs_you) != intent ||
        (visible && started <= registration.badge_retired_at)) return;
  }
  if (base::TimeTicks::Now() >= expires || queue->NotchRevoked() || !authority.Run()) return;
  if (!queue->NotchScopeReady()) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&ApplyNotchCompletionBadge, queue, std::move(lease),
                                  std::move(badge), std::move(authority), expires,
                                  visible, needs_you, intent, started),
        base::Milliseconds(100));
    return;
  }
  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    if (FindShellLease(registration, lease, /*notify=*/false) != queue ||
        BadgeIntentRevision(registration, needs_you) != intent ||
        (visible && started <= registration.badge_retired_at)) return;
    if (!visible && (registration.badge_owner != queue ||
                     registration.badge_needs_you != needs_you)) return;
    // Needs-you attention takes precedence over a queued completion pop. A
    // completion that arrives during an unresolved wait is stale once the
    // amber marker owns the menu-bar item.
    if (visible && !needs_you && registration.badge_owner == queue &&
        registration.badge_needs_you) return;
    registration.badge_owner = visible ? queue : nullptr;
    registration.badge_needs_you = visible && needs_you;
    ++registration.badge_revision;
  }
  badge.Run(visible, needs_you);
}

void DispatchNotchCompletionBadge(const base::DictValue& request) {
  const auto* lease = request.FindString("lease");
  const auto visible = request.FindBool("visible");
  if (!lease || !base::Uuid::ParseLowercase(*lease).is_valid() || !visible)
    return;
  const auto needs_you_value = request.FindBool("needsYou");
  const bool needs_you = needs_you_value.value_or(false);
  const size_t expected_size = *visible
                                   ? (needs_you ? 4u : 3u)
                                   : (needs_you ? 3u : 2u);
  if (request.size() != expected_size || (needs_you && !needs_you_value))
    return;
  base::TimeTicks started;
  if (*visible) {
    const auto ticks = request.FindDouble("startedTicksUs");
    const double now = static_cast<double>(base::TimeTicks::Now().since_origin().InMicroseconds());
    if (!base::TimeTicks::IsConsistentAcrossProcesses() || !ticks || !std::isfinite(*ticks) ||
        *ticks <= 0 || *ticks > now || now - *ticks > 30'000'000) return;
    started = base::TimeTicks() + base::Microseconds(static_cast<int64_t>(*ticks));
  }
  scoped_refptr<DesktopDutyQueue> queue;
  scoped_refptr<base::SingleThreadTaskRunner> ui;
  PublishNotchCompletionBadge badge;
  uint64_t intent = 0;
  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    queue = FindShellLease(registration, *lease, /*notify=*/false);
    ui = registration.ui;
    badge = registration.completion_badge;
    if (queue && ui && badge && (!*visible || started > registration.badge_retired_at))
      intent = ++BadgeIntentRevision(registration, needs_you);
  }
  if (!queue || !ui || !badge || !intent) return;
  auto authority = queue->PinNotchBadgeDelivery();
  if (!authority) return;
  ui->PostTask(FROM_HERE, base::BindOnce(
      &ApplyNotchCompletionBadge, queue, *lease, std::move(badge), std::move(authority),
      base::TimeTicks::Now() + base::Seconds(2), *visible, needs_you, intent,
      started));
}

void DispatchNotchEngineRead(const base::DictValue& request) {
  const auto* lease = request.FindString("lease");
  const auto* id = request.FindString("id");
  const auto* path = request.FindString("path");
  if (request.size() != 3u || !lease ||
      !base::Uuid::ParseLowercase(*lease).is_valid() || !id ||
      !base::Uuid::ParseLowercase(*id).is_valid() || !path ||
      path->size() > 4096) {
    return;
  }
  scoped_refptr<DesktopDutyQueue> queue;
  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    queue = FindShellLease(registration, *lease, /*notify=*/true);
  }
  if (!queue) {
    return;
  }
  auto reader = queue->BeginNotchRead();
  if (!reader) {
    return;
  }
  if (!base::ThreadPool::PostTask(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
          base::BindOnce(
              [](scoped_refptr<DesktopDutyQueue> queue, NotchEngineReader read,
                 std::string id, std::string path) {
                base::ScopedClosureRunner done(
                    base::BindOnce(&DesktopDutyQueue::EndNotchRead, queue));
                if (!queue->NotchScopeReady()) {
                  return;
                }
                auto reply = read.Run(path).value_or(
                    base::DictValue().Set("status", 503).Set("body", ""));
                reply.Set("id", std::move(id));
                reply.Set("lease", queue->ShellLease(/*notify=*/true));
                queue->Push({"desktop.notch_read_complete",
                             std::move(reply),
                             base::TimeTicks::Now() + base::Seconds(5),
                             {}});
              },
              queue, std::move(reader), *id, *path))) {
    queue->EndNotchRead();
  }
}

namespace {

void PostLocalAssistWithFence(NotchDeliveryFence current,
                              base::OnceCallback<void(bool)> complete);

}  // namespace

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
  const auto* item = request.FindString("item");
  const auto count = request.FindInt("count");
  const auto* tool = request.FindString("tool");
  std::optional<DesktopOrbTool> orb_tool;
  if (*verb == "open_orb_tool" && *label == "magician-notch-orb" &&
      request.size() == 5 && tool) {
    if (*tool == "assist") {
      orb_tool = DesktopOrbTool::kAssist;
    } else if (*tool == "quick_automate") {
      orb_tool = DesktopOrbTool::kQuickAutomate;
    }
  }
  const bool live_work = *verb == "open_live_work" &&
                         *label == "magician-notch-orb" &&
                         request.size() == 5 && item && item->size() <= 1024;
  const bool open =
      live_work || (*verb == "open" && path && path->size() <= 2048);
  const bool publish =
      *verb == "count" && *label == "notify-overlay" && count && *count >= 0;
  if (!open && !publish && !orb_tool) {
    return;
  }
  scoped_refptr<DesktopDutyQueue> queue;
  scoped_refptr<base::SingleThreadTaskRunner> ui;
  OpenDesktopPath opener;
  OpenDesktopOrbTool tool_opener;
  PublishPendingApprovalCount counter;
  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    queue = FindShellLease(registration, *lease, *label == "notify-overlay");
    ui = registration.ui;
    opener = live_work ? registration.open_live_work : registration.open;
    tool_opener = registration.open_orb_tool;
    counter = registration.count;
  }
  if (!queue) {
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
  if (!ui || (open && !opener) || (publish && !counter) ||
      (orb_tool == DesktopOrbTool::kQuickAutomate && !tool_opener)) {
    std::move(complete).Run(false);
    return;
  }
  auto authority = queue->PinNotchDelivery();
  if (!authority) {
    std::move(complete).Run(false);
    return;
  }
  ui->PostTask(
      FROM_HERE,
      base::BindOnce(
          [](scoped_refptr<DesktopDutyQueue> queue, OpenDesktopPath opener,
             OpenDesktopOrbTool tool_opener,
             PublishPendingApprovalCount counter, std::string target, int count,
             std::optional<DesktopOrbTool> orb_tool, bool open, bool notify,
             base::TimeTicks expires, NotchDeliveryFence authority,
             base::OnceCallback<void(bool)> complete) {
            bool current;
            {
              auto& registration = GetRegistration();
              base::AutoLock lock(registration.lock);
              current = FindShellLease(registration, queue->ShellLease(notify),
                                       notify) == queue;
            }
            if (!current || !queue->NotchScopeReady() ||
                base::TimeTicks::Now() >= expires || !authority.Run()) {
              std::move(complete).Run(false);
              return;
            }
            if (orb_tool == DesktopOrbTool::kAssist) {
              if (ShouldRouteOrbAssistToFloor(
                      chrome::PackagedMagicanFloorOwnsChat(
                          chrome::GetMagicanUiOrigin()),
                      tool_opener.is_bound()) &&
                  tool_opener.Run(DesktopOrbTool::kAssist)) {
                std::move(complete).Run(true);
                return;
              }
              auto still_current = base::BindRepeating(
                  [](scoped_refptr<DesktopDutyQueue> queue,
                     base::TimeTicks expires,
                     const NotchDeliveryFence& authority) {
                    if (base::TimeTicks::Now() >= expires ||
                        !queue->NotchScopeReady() || !authority.Run()) {
                      return false;
                    }
                    auto& registration = GetRegistration();
                    base::AutoLock lock(registration.lock);
                    return FindShellLease(registration,
                                          queue->ShellLease(false),
                                          false) == queue;
                  },
                  queue, expires, std::move(authority));
              PostLocalAssistWithFence(std::move(still_current),
                                       std::move(complete));
              return;
            }
            if (orb_tool) {
              std::move(complete).Run(tool_opener.Run(*orb_tool));
              return;
            }
            std::move(complete).Run(open ? opener.Run(target)
                                         : counter.Run(count));
          },
          std::move(queue), std::move(opener), std::move(tool_opener),
          std::move(counter), open ? *(live_work ? item : path) : std::string(),
          count.value_or(0), orb_tool, open, *label == "notify-overlay",
          base::TimeTicks::Now() + base::Seconds(2), std::move(authority),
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
                                    std::optional<AssistOutcome> outcome) {
    auto payload = base::DictValue()
                       .Set("lease", queue->SurfaceLease(true))
                       .Set("presentation", presentation)
                       .Set("id", std::move(id));
    base::OnceClosure acknowledge;
    std::optional<base::DictValue> refreshed_probe;
    AssistValidity authorize;
    if (outcome && queue->IsAssistCurrent(presentation)) {
      payload.Set("result", std::move(outcome->result));
      acknowledge = std::move(outcome->acknowledge_delivery);
      refreshed_probe = std::move(outcome->refreshed_probe);
      authorize = std::move(outcome->authorize_delivery);
    }
    Message check{Message::Kind::kRequest, 1, kAssistComplete, payload.Clone()};
    if (!Encode(check)) {
      payload.Remove("result");
      acknowledge.Reset();
      refreshed_probe.reset();
      authorize.Reset();
    }
    const bool awaiting_retry_ack = refreshed_probe.has_value();
    if (started && !awaiting_retry_ack) {
      queue->FinishAssistRequest(presentation);
    }
    DesktopRouteCallback reply;
    if (awaiting_retry_ack) {
      // Continue on the old probe unless the signed surface accepted the
      // refreshed target. The supervisor handles this reply before later
      // Generate events from that surface.
      reply = base::BindOnce(
          [](scoped_refptr<DesktopDutyQueue> queue, std::string presentation,
             std::optional<base::DictValue> refreshed_probe,
             DesktopRouteReply accepted) {
            if (accepted.status == 200 &&
                accepted.body.FindBool("accepted").value_or(false)) {
              queue->InstallAssistProbe(presentation,
                                        std::move(refreshed_probe));
            }
            queue->FinishAssistRequest(presentation);
          },
          queue, presentation, std::move(refreshed_probe));
    } else if (acknowledge) {
      reply = base::BindOnce(
          [](base::OnceClosure acknowledge, DesktopRouteReply accepted) {
            if (accepted.status == 200 &&
                accepted.body.FindBool("accepted").value_or(false)) {
              base::ThreadPool::PostTask(
                  FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
                  std::move(acknowledge));
            }
          },
          std::move(acknowledge));
    }
    if (!queue->Push({kAssistComplete, std::move(payload),
                      base::TimeTicks::Now() + base::Seconds(2),
                      std::move(reply), std::nullopt, std::move(authorize)}) &&
        awaiting_retry_ack) {
      queue->FinishAssistRequest(presentation);
    }
  });
  auto probe = queue->TakeAssistRequest(event);
  if (!probe) {
    std::move(complete).Run(queue, *presentation, *id, false, std::nullopt);
    return;
  }
  auto current = base::BindRepeating(
      [](scoped_refptr<DesktopDutyQueue> queue,
         const std::string& presentation) {
        auto& registration = GetRegistration();
        {
          base::AutoLock lock(registration.lock);
          if (registration.queue != queue) {
            return false;
          }
        }
        return queue->IsAssistCurrent(presentation);
      },
      queue, *presentation);
  auto publish_delta = base::BindRepeating(
      [](scoped_refptr<DesktopDutyQueue> queue,
         std::string presentation, std::string_view chat_turn_id,
         std::string_view delta) {
        return queue->PublishAssistDraftDelta(presentation, chat_turn_id,
                                              delta);
      },
      queue, *presentation);
  content::GetUIThreadTaskRunner({})->PostTask(
      FROM_HERE,
      base::BindOnce(std::move(run), std::move(*probe),
                     *event.payload.FindString("action"),
                     *event.payload.FindString("personality"),
                     *event.payload.FindString("prompt"), std::move(current),
                     std::move(publish_delta),
                     base::BindOnce(std::move(complete), queue, *presentation,
                                    *id, true)));
}

bool PushDrawOverlayCoachStep(base::DictValue coach_step) {
#if BUILDFLAG(IS_MAC)
  scoped_refptr<DesktopDutyQueue> queue;
  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    queue = registration.queue;
  }
  if (!queue) {
    return false;
  }
  base::DictValue body;
  body.Set("coach_step", std::move(coach_step));
  base::DictValue params;
  params.Set("lease", queue->SurfaceLease(/*assist=*/false));
  params.Set("body", std::move(body));
  return queue->Push({"desktop.coach_step", std::move(params),
                      base::TimeTicks::Now() + base::Seconds(3),
                      base::BindOnce([](DesktopRouteReply) {})});
#else
  return false;
#endif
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

  const bool assist = command == "desktop.assist_open";
  const auto deadline = base::TimeTicks::Now() + base::Seconds(3);
  base::DictValue params;
  params.Set("lease", queue->SurfaceLease(assist));
  if (!assist) {
    params.Set("body", std::move(body));
    return queue->Push({std::move(command), std::move(params), deadline,
                        std::move(reply)});
  }

  const auto* token = body.FindString("browserAssistProbe");
  if (!token || token->empty() || body.size() != 1u) {
    return false;
  }
  params.Set("enabled", assist_enabled);
  params.Set("excluded_apps", excluded_apps.Clone());
  return content::GetUIThreadTaskRunner({})->PostTask(
      FROM_HERE,
      base::BindOnce(
          [](scoped_refptr<DesktopDutyQueue> queue, std::string token,
             base::DictValue params, DesktopRouteCallback reply,
             base::TimeTicks deadline, bool assist_enabled) {
            if (base::TimeTicks::Now() >= deadline) {
              std::move(reply).Run(Unavailable());
              return;
            }
            auto replies = base::SplitOnceCallback(std::move(reply));
            const bool queued = AdmitAssistMenuProbe(
                token,
                [&](base::DictValue menu_context, base::DictValue probe,
                    base::OnceClosure publish_document) {
                  if (const std::string* display =
                          menu_context.FindString("display");
                      display && *display == "menu") {
                    params.Set("display", "menu");
                  }
                  params.Set("body", std::move(menu_context));
                  if (assist_enabled) {
                    return queue->PushBrowserAssist(
                        std::move(params), std::move(probe),
                        std::move(publish_document), deadline,
                        std::move(replies.first));
                  }
                  return queue->Push({"desktop.assist_open", std::move(params),
                                     deadline, std::move(replies.first)});
                });
            if (!queued) {
              std::move(replies.second).Run(Unavailable());
            }
          },
          queue, *token, std::move(params),
          std::move(reply), deadline, assist_enabled));
}

namespace {

bool QueueOpenedAssist(bool enabled,
                       const base::ListValue& excluded_apps,
                       base::DictValue body,
                       scoped_refptr<DesktopDutyQueue> expected = nullptr) {
  if (!host::HostGatewayServing()) {
    return false;
  }
  scoped_refptr<DesktopDutyQueue> queue;
  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    queue = registration.queue;
  }
  if (!queue || (expected && expected != queue) || !queue->connected()) {
    return false;
  }
  base::DictValue params;
  // The body stays empty on the hotkey's first push. A probe follow-up
  // carries state, so the helper does not read the frontmost app again.
  // Leaving the presentation alone keeps a right-click probe.
  params.Set("body", std::move(body));
  params.Set("lease", std::string(queue->SurfaceLease(true)));
  params.Set("enabled", enabled);
  params.Set("excluded_apps", excluded_apps.Clone());
  params.Set("display", "menu");
  // The explicit hotkey can summon the Composer without a browser probe.
  // An empty probe can never authorize capture or generation.
  return queue->PushBrowserAssist(std::move(params), base::DictValue(),
                                  base::DoNothing(),
                                  base::TimeTicks::Now() + base::Seconds(3),
                                  base::BindOnce([](DesktopRouteReply) {}));
}

void PushAdmittedAssist(bool enabled,
                        base::ListValue excluded,
                        base::DictValue body) {
  DCHECK(content::BrowserThread::CurrentlyOn(content::BrowserThread::UI));
  // The body is a copy. A tab or document change in the same window
  // cannot revoke it after it is queued, so this open stays unavailable.
  (void)enabled;
  (void)excluded;
  (void)body;
}

void QueueProbedAssist(base::DictValue body) {
  if (!host::HostGatewayServing()) {
    return;
  }
  const auto config = settings::ReadConfigFile(settings::ConfigPathForHome(
      base::GetHomeDir(), settings::CurrentOsName()));
  const auto loaded =
      config ? settings::ReadAssistPolicy(*config) : std::nullopt;
  if (!loaded) {
    return;
  }
  base::ListValue excluded;
  for (const std::string& app : loaded->excluded_apps) {
    excluded.Append(app);
  }
  // The settings read blocked. Recheck the foreground document on the UI
  // thread before the helper is allowed to treat this body as admitted.
  content::GetUIThreadTaskRunner({})->PostTask(
      FROM_HERE, base::BindOnce(&PushAdmittedAssist, loaded->enabled,
                                std::move(excluded), std::move(body)));
}

void OnAssistProbed(std::string app,
                    std::string window_title,
                    int pid,
                    std::string window_key,
                    menus::ControlResult result) {
  if (!host::HostGatewayServing() || !result.has_value()) {
    return;
  }
  std::optional<base::DictValue> body =
      BodyFromBrowserProbe(*result, app, window_title);
  if (!body) {
    return;
  }
  body->Set("pid", pid);
  body->Set("windowKey", window_key);
  body->Set("bundleId", kBrowserBundleId);
  base::ThreadPool::PostTask(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
      base::BindOnce(&QueueProbedAssist, std::move(*body)));
}

void ProbeAutomationAssist(std::string app,
                           std::string window_title,
                           int pid,
                           std::string window_key) {
  DCHECK(content::BrowserThread::CurrentlyOn(content::BrowserThread::UI));
  if (!host::HostGatewayServing()) {
    return;
  }
  auto* link = magican::GetAutomationLink();
  Profile* profile = link ? link->GetAutomationProfile() : nullptr;
  if (!profile) {
    return;
  }
  menus::ProbeContextualAssist(
      profile, base::BindOnce(&OnAssistProbed, std::move(app),
                              std::move(window_title), pid,
                              std::move(window_key)));
}

}  // namespace

bool QueueLocalAssist(bool enabled, const base::ListValue& excluded_apps) {
  return QueueOpenedAssist(enabled, excluded_apps, base::DictValue());
}

void DispatchDesktopAssistProbe(const base::DictValue& payload) {
  if (!host::HostGatewayServing()) {
    return;
  }
  const auto* display = payload.FindString("display");
  const std::optional<int> pid = payload.FindInt("pid");
  const auto* window_key = payload.FindString("windowKey");
  const auto* bundle = payload.FindString("bundleId");
  if (!display || *display != "menu" || !pid || *pid <= 0 || !window_key ||
      window_key->empty() || !bundle || *bundle != kBrowserBundleId) {
    return;
  }
  std::string app;
  std::string window_title;
  if (const auto* value = payload.FindString("app")) {
    app = *value;
  }
  if (const auto* value = payload.FindString("windowTitle")) {
    window_title = *value;
  }
  if (app.empty() || window_title.empty()) {
    return;
  }
  content::GetUIThreadTaskRunner({})->PostTask(
      FROM_HERE,
      base::BindOnce(&ProbeAutomationAssist, std::move(app),
                     std::move(window_title), *pid, std::string(*window_key)));
}

namespace {

struct CatalogSlot {
  base::Lock lock;
  std::optional<CatalogCache> cache GUARDED_BY(lock);
};

CatalogSlot& GetCatalogSlot() {
  static base::NoDestructor<CatalogSlot> slot;
  return *slot;
}

bool AssistReplyTarget(const base::DictValue& payload,
                       std::string* id,
                       std::string* label,
                       std::string* lease) {
  const auto* raw_id = payload.FindString("id");
  const auto* raw_label = payload.FindString("label");
  const auto* raw_lease = payload.FindString("lease");
  if (!raw_id || !raw_label || !raw_lease ||
      *raw_label != "contextual-assist" ||
      !base::Uuid::ParseLowercase(*raw_id).is_valid() ||
      !base::Uuid::ParseLowercase(*raw_lease).is_valid()) {
    return false;
  }
  *id = *raw_id;
  *label = *raw_label;
  *lease = *raw_lease;
  return true;
}

scoped_refptr<DesktopDutyQueue> ConnectedAssistQueue(std::string_view lease) {
  scoped_refptr<DesktopDutyQueue> queue;
  {
    auto& registration = GetRegistration();
    base::AutoLock lock(registration.lock);
    queue = registration.queue;
  }
  if (!queue || !queue->connected() || queue->SurfaceLease(true) != lease) {
    return nullptr;
  }
  return queue;
}

void PushAssistReply(
    const std::string& method,
    base::DictValue params,
    base::RepeatingCallback<bool()> authorize_data_reply = {}) {
  auto queue = ConnectedAssistQueue(*params.FindString("lease"));
  if (!queue) {
    return;
  }
  queue->Push({method, std::move(params),
               base::TimeTicks::Now() + base::Seconds(3),
               base::BindOnce([](DesktopRouteReply) {}), std::nullopt,
               std::move(authorize_data_reply)});
}

}  // namespace

void DispatchDesktopAssistCatalog(const base::DictValue& payload) {
  std::string id;
  std::string label;
  std::string lease;
  if (!AssistReplyTarget(payload, &id, &label, &lease)) {
    return;
  }
  base::ThreadPool::PostTask(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      base::BindOnce(
          [](std::string id, std::string label, std::string lease) {
            std::optional<base::ListValue> fresh;
            {
              auto& slot = GetCatalogSlot();
              base::AutoLock lock(slot.lock);
              if (slot.cache) {
                const CatalogChoice cached = ChooseAssistCatalog(
                    base::TimeTicks::Now(), &*slot.cache, nullptr);
                if (cached.cache.fetched_at == slot.cache->fetched_at) {
                  fresh = cached.states.Clone();
                }
              }
            }
            if (!fresh) {
              const std::optional<base::ListValue> fetched =
                  FetchAssistActionCatalog();
              auto& slot = GetCatalogSlot();
              base::AutoLock lock(slot.lock);
              const CatalogChoice choice = ChooseAssistCatalog(
                  base::TimeTicks::Now(),
                  slot.cache ? &*slot.cache : nullptr,
                  fetched ? &*fetched : nullptr);
              slot.cache = choice.cache.Clone();
              fresh = choice.states.Clone();
            }
            base::DictValue params;
            params.Set("id", id);
            params.Set("label", label);
            params.Set("lease", lease);
            params.Set("states", std::move(*fresh));
            PushAssistReply(kAssistCatalogResultEvent, std::move(params));
          },
          std::move(id), std::move(label), std::move(lease)));
}

void DispatchDesktopAssistData(const base::DictValue& payload) {
  std::string id;
  std::string label;
  std::string lease;
  const auto* operation = payload.FindString("operation");
  const auto* selection = payload.FindDict("selection");
  if (!operation || !AssistReplyTarget(payload, &id, &label, &lease)) {
    return;
  }
  const bool save = *operation == "save_selection";
  const auto* presentation = payload.FindString("presentation");
  if (save ? (!selection || payload.size() != (presentation ? 6u : 5u))
           : (*operation != "personalities" || payload.size() != 4)) {
    return;
  }
  auto queue = ConnectedAssistQueue(lease);
  if (!queue) {
    return;
  }
  base::ThreadPool::PostTask(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      base::BindOnce(
          [](scoped_refptr<DesktopDutyQueue> queue, std::string id,
             std::string label, std::string lease, std::string presentation,
             std::optional<base::DictValue> selection) {
            auto probe = queue->CurrentAssistProbe(presentation);
            const auto* probe_state = probe ? probe->FindString("state") : nullptr;
            const bool secure = probe_state && *probe_state == "secure";
            auto scope = queue->PinNotchDelivery();
            auto current = base::BindRepeating(
                [](scoped_refptr<DesktopDutyQueue> queue,
                   const std::string& lease,
                   const NotchDeliveryFence& scope) {
                  return scope && queue->NotchScopeReady() && scope.Run() &&
                         ConnectedAssistQueue(lease) == queue;
                },
                queue, lease, scope);
            std::optional<base::DictValue> data;
            if (current.Run() && !(selection && secure)) {
              data = selection
                         ? SaveAssistSelection(std::move(*selection), current)
                         : FetchAssistPersonalities(current);
            }
            auto reply = base::DictValue()
                             .Set("id", id)
                             .Set("label", label)
                             .Set("lease", lease);
            if (data && current.Run()) {
              const auto* excerpt_id = data->FindString("drop_id");
              if (probe && excerpt_id) {
                content::GetUIThreadTaskRunner({})->PostTask(
                    FROM_HERE,
                    base::BindOnce(
                        [](scoped_refptr<DesktopDutyQueue> queue,
                           std::string presentation, AssistValidity current,
                           base::DictValue probe, std::string excerpt_id) {
                          if (current.Run() &&
                              queue->IsAssistCurrent(presentation)) {
                            NotifyBrowserAssistExcerptSaved(probe, excerpt_id);
                          }
                        },
                        queue, std::move(presentation), current,
                        std::move(*probe), *excerpt_id));
              }
              data->Remove("drop_id");
              reply.Set("data", std::move(*data));
              if (!Encode({Message::Kind::kRequest, 1, kAssistDataResultEvent,
                           reply.Clone()})) {
                reply.Remove("data");
              }
            }
            PushAssistReply(kAssistDataResultEvent, std::move(reply),
                            std::move(scope));
          },
          std::move(queue), std::move(id), std::move(label), std::move(lease),
          presentation ? *presentation : std::string(),
          selection ? std::optional<base::DictValue>(selection->Clone())
                    : std::nullopt));
}

void DispatchDesktopAssistConfig(const base::DictValue& payload) {
  std::string id;
  std::string label;
  std::string lease;
  if (!AssistReplyTarget(payload, &id, &label, &lease)) {
    return;
  }
  base::ThreadPool::PostTask(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
      base::BindOnce(
          [](std::string id, std::string label, std::string lease) {
            const auto config = settings::ReadConfigFile(
                settings::ConfigPathForHome(base::GetHomeDir(),
                                            settings::CurrentOsName()));
            const auto loaded =
                config ? settings::ReadAssistSurfaceConfig(*config)
                       : std::nullopt;
            base::DictValue params;
            params.Set("id", id);
            params.Set("label", label);
            params.Set("lease", lease);
            params.Set("ok", loaded.has_value());
            if (loaded) {
              base::DictValue assist;
              assist.Set("enabled", loaded->enabled);
              assist.Set("show_on_selected_text",
                         loaded->show_on_selected_text);
              assist.Set("show_in_writable_fields",
                         loaded->show_in_writable_fields);
              assist.Set("explicit_hotkey_only", loaded->explicit_hotkey_only);
              assist.Set("default_personality", loaded->default_personality);
              params.Set("config",
                         base::DictValue()
                             .Set("contextual_assist", std::move(assist))
                             .Set("network", base::DictValue().Set(
                                                 "magician_port",
                                                 loaded->magician_port)));
            }
            PushAssistReply(kAssistConfigResultEvent, std::move(params));
          },
          std::move(id), std::move(label), std::move(lease)));
}

void PostAssistWatch(bool running, bool paused) {
  base::ThreadPool::PostTask(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
      base::BindOnce(
          [](bool running, bool paused) {
            scoped_refptr<DesktopDutyQueue> queue;
            {
              auto& registration = GetRegistration();
              base::AutoLock lock(registration.lock);
              queue = registration.queue;
            }
            if (!queue || !queue->connected()) {
              return;
            }
            // Re-read here. The listener can exit after this task was posted.
            // Deliver this watch as off so the chip stops sampling.
            if (!host::HostGatewayServing()) {
              running = false;
            }
            base::DictValue params;
            params.Set("lease", std::string(queue->SurfaceLease(true)));
            params.Set("paused", paused);
            params.Set("running", running);
            if (running) {
              const auto config = settings::ReadConfigFile(
                  settings::ConfigPathForHome(base::GetHomeDir(),
                                              settings::CurrentOsName()));
              const auto loaded =
                  config ? settings::ReadAssistSurfaceConfig(*config)
                         : std::nullopt;
              if (!loaded) {
                params.Set("running", false);
              } else {
                params.Set("enabled", loaded->enabled);
                params.Set("show_on_selected_text",
                           loaded->show_on_selected_text);
                params.Set("show_in_writable_fields",
                           loaded->show_in_writable_fields);
                params.Set("explicit_hotkey_only",
                           loaded->explicit_hotkey_only);
                base::ListValue excluded;
                for (const std::string& app : loaded->excluded_apps) {
                  excluded.Append(app);
                }
                params.Set("excluded_apps", std::move(excluded));
              }
            }
            queue->Push({kAssistWatchEvent, std::move(params),
                         base::TimeTicks::Now() + base::Seconds(3),
                         base::BindOnce([](DesktopRouteReply) {})});
          },
          running, paused));
}

namespace {

void PostLocalAssistWithFence(NotchDeliveryFence current,
                              base::OnceCallback<void(bool)> complete) {
  scoped_refptr<DesktopDutyQueue> expected;
  if (current) {
    {
      auto& registration = GetRegistration();
      base::AutoLock lock(registration.lock);
      expected = registration.queue;
    }
    if (!expected || !current.Run()) {
      std::move(complete).Run(false);
      return;
    }
  }
  auto replies = base::SplitOnceCallback(std::move(complete));
  if (!base::ThreadPool::PostTask(
          FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
          base::BindOnce(
              [](NotchDeliveryFence current,
                 scoped_refptr<DesktopDutyQueue> expected,
                 base::OnceCallback<void(bool)> complete) {
                const auto config =
                    settings::ReadConfigFile(settings::ConfigPathForHome(
                        base::GetHomeDir(), settings::CurrentOsName()));
                const auto loaded =
                    config ? settings::ReadAssistPolicy(*config) : std::nullopt;
                if (!loaded || (current && !current.Run())) {
                  std::move(complete).Run(false);
                  return;
                }
                base::ListValue excluded;
                for (const std::string& app : loaded->excluded_apps) {
                  excluded.Append(app);
                }
                std::move(complete).Run(
                    QueueOpenedAssist(loaded->enabled, excluded,
                                      base::DictValue(), std::move(expected)));
              },
              std::move(current), std::move(expected),
              std::move(replies.first)))) {
    std::move(replies.second).Run(false);
  }
}

}  // namespace

void PostLocalAssist() {
  PostLocalAssistWithFence({}, base::BindOnce([](bool) {}));
}

}  // namespace magican::helpers
