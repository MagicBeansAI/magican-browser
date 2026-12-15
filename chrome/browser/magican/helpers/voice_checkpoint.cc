// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/voice_checkpoint.h"

#include <utility>

#include "base/base64.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/logging.h"
#include "base/power_monitor/power_monitor.h"
#include "base/strings/string_util.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/uuid.h"
#include "chrome/browser/magican/helpers/drop_speech.h"
#include "chrome/browser/magican/helpers/tutor_coach_action.h"
#include "content/public/browser/browser_task_traits.h"
#include "content/public/browser/browser_thread.h"
#include "chrome/browser/magican/helpers/supervisor.h"
#include "chrome/browser/magican/settings/settings_store.h"

namespace magican::helpers {
namespace {

constexpr auto kVoiceIo = base::Milliseconds(500);
constexpr auto kRecordingTestDuration = base::Seconds(3);
constexpr char kRecordingTestCollision[] =
    "Stop the active voice note or live PTT session before running the "
    "recording test.";
constexpr char kRecordingTestUnavailable[] =
    "The voice recording test is unavailable.";

base::DictValue RecordingTestError(const char* error) {
  return base::DictValue().Set("ok", false).Set("error", error);
}

bool Accepted(const std::optional<Message>& result) {
  return result && result->kind == Message::Kind::kResult;
}

bool ValidSurfaceLease(std::string_view lease) {
  return !lease.empty() && lease.size() <= 64 &&
         base::ContainsOnlyChars(lease,
                                 "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKL"
                                 "MNOPQRSTUVWXYZ0123456789-_");
}

const std::string* ReplyCode(const std::optional<Message>& reply) {
  return reply ? reply->payload.FindString("code") : nullptr;
}

bool OnBatteryPower() {
  const auto* power = base::PowerMonitor::GetInstance();
  return power->IsInitialized() && power->IsOnBatteryPower();
}

const char* GestureName(VoiceGesture gesture) {
  switch (gesture) {
    case VoiceGesture::kHoldStart:
      return "hold_start";
    case VoiceGesture::kHoldRelease:
      return "hold_release";
    case VoiceGesture::kCancel:
      return "cancel";
  }
}

}  // namespace

GestureQueue::GestureQueue() = default;
GestureQueue::~GestureQueue() = default;

VoicePowerPolicy::VoicePowerPolicy() = default;

void GestureQueue::Push(VoiceGesture event) {
  base::AutoLock lock(lock_);
  holding_ = event == VoiceGesture::kHoldStart;
  if (queued_.size() >= 16) {
    queued_.clear();
    holding_ = false;
    queued_.push_back(VoiceGesture::kCancel);
    return;
  }
  queued_.push_back(event);
}

std::optional<VoiceGesture> GestureQueue::Take() {
  base::AutoLock lock(lock_);
  if (queued_.empty()) {
    return std::nullopt;
  }
  const auto gesture = queued_.front();
  queued_.pop_front();
  return gesture;
}

void GestureQueue::Clear() {
  base::AutoLock lock(lock_);
  queued_.clear();
  holding_ = false;
}

bool GestureQueue::Holding() {
  base::AutoLock lock(lock_);
  return holding_;
}

bool GestureQueue::HasPending() {
  base::AutoLock lock(lock_);
  return !queued_.empty();
}

VoiceUiBridge::VoiceUiBridge() = default;
VoiceUiBridge::~VoiceUiBridge() = default;

void VoiceUiBridge::SetTutorFocus(bool active) {
  settings_focus_.store(active, std::memory_order_release);
}

void VoiceUiBridge::SetDrawTutorFocus(bool active, std::string_view lease) {
  base::AutoLock lock(lock_);
  if (active) {
    draw_focus_ = true;
    draw_focus_lease_ = std::string(lease);
    return;
  }
  if (draw_focus_lease_ == lease) {
    draw_focus_ = false;
    draw_focus_lease_.clear();
  }
}

void VoiceUiBridge::ClearDrawTutorFocus() {
  base::AutoLock lock(lock_);
  draw_focus_ = false;
  draw_focus_lease_.clear();
}

bool VoiceUiBridge::tutor_focus() const {
  if (settings_focus_.load(std::memory_order_acquire)) {
    return true;
  }
  base::AutoLock lock(lock_);
  return draw_focus_;
}

void VoiceUiBridge::SetVoiceShortcutReady(bool ready) {
  voice_shortcut_ready_.store(ready, std::memory_order_release);
}

bool VoiceUiBridge::VoiceShortcutActive(bool tap_active) const {
  return tap_active && voice_shortcut_ready_.load(std::memory_order_acquire);
}

bool VoiceUiBridge::RecordingTestOutstanding() const {
  base::AutoLock lock(lock_);
  return static_cast<bool>(recording_done_);
}

bool VoiceUiBridge::BeginRecordingTest(RecordingDone* done, std::string* id) {
  base::AutoLock lock(lock_);
  if (recording_done_ || !done || !*done || !id) {
    return false;
  }
  recording_done_ = std::move(*done);
  recording_requested_ = true;
  recording_expired_ = false;
  recording_test_id_ = base::Uuid::GenerateRandomV4().AsLowercaseString();
  *id = recording_test_id_;
  return true;
}

void VoiceUiBridge::ExpireRecordingTest(const std::string& id) {
  base::AutoLock lock(lock_);
  if (id == recording_test_id_ && recording_done_) {
    recording_expired_ = true;
  }
}

bool VoiceUiBridge::RecordingTestExpired(const std::string& id) const {
  base::AutoLock lock(lock_);
  return id == recording_test_id_ && recording_expired_;
}

std::string VoiceUiBridge::ConsumeRecordingRequest() {
  base::AutoLock lock(lock_);
  if (!std::exchange(recording_requested_, false)) {
    return std::string();
  }
  return recording_test_id_;
}

void VoiceUiBridge::CompleteRecordingTest(const std::string& id,
                                          base::DictValue result) {
  RecordingDone done;
  {
    base::AutoLock lock(lock_);
    if (id != recording_test_id_ || !recording_done_) {
      return;
    }
    recording_requested_ = false;
    recording_expired_ = false;
    recording_test_id_.clear();
    done = std::move(recording_done_);
  }
  std::move(done).Run(std::move(result));
}

void VoiceUiBridge::CompleteRecordingTest(base::DictValue result) {
  RecordingDone done;
  {
    base::AutoLock lock(lock_);
    recording_requested_ = false;
    recording_expired_ = false;
    recording_test_id_.clear();
    done = std::move(recording_done_);
  }
  if (done) {
    std::move(done).Run(std::move(result));
  }
}

VoiceCheckpoint::VoiceCheckpoint(std::string duty,
                                 std::string wake_phrase,
                                 scoped_refptr<GestureQueue> gestures,
                                 std::string surface_lease,
                                 scoped_refptr<WakeRecovery> wake_recovery,
                                 bool share_microphone,
                                 scoped_refptr<VoicePowerPolicy> power_policy,
                                 scoped_refptr<VoiceUiBridge> ui)
    : duty_(std::move(duty)),
      wake_phrase_(std::move(wake_phrase)),
      lease_(base::Uuid::GenerateRandomV4().AsLowercaseString()),
      gestures_(std::move(gestures)),
      surface_lease_(std::move(surface_lease)),
      wake_recovery_(std::move(wake_recovery)),
      share_microphone_(share_microphone),
      power_policy_(std::move(power_policy)),
      ui_(std::move(ui)) {}

void VoiceCheckpoint::ReleaseTutorFocus() {
  if (!ui_) {
    return;
  }
  ui_->SetTutorFocus(false);
  ui_->ClearDrawTutorFocus();
}

VoiceCheckpoint::~VoiceCheckpoint() {
  ReleaseTutorFocus();
  if (ui_) {
    ui_->CompleteRecordingTest(
        base::DictValue()
            .Set("ok", false)
            .Set("error", "The voice helper restarted."));
  }
  if (transport_) {
    transport_->Close();
  }
  gestures_->Clear();
  // A helper disconnect or restart ends the session: never leave the Mac
  // held awake by a checkpoint that no longer exists.
  if (power_held_) {
    if (auto hold = GetVoicePowerHold()) {
      hold.Run(false);
    }
  }
}

void VoiceCheckpoint::SyncPowerHold() {
  // Desktop's orb window was open while armed for the wake phrase, through
  // a conversation and while a press-to-talk session was parked
  // (orb_state.rs:158-169).
  bool live = wake_armed_;
  if (transport_) {
    switch (transport_->state()) {
      case VoiceConnectionState::kStarting:
      case VoiceConnectionState::kReengaging:
      case VoiceConnectionState::kReady:
        live = true;
        break;
      case VoiceConnectionState::kIdle:
      case VoiceConnectionState::kIdleEnded:
      case VoiceConnectionState::kFailed:
        break;
    }
  }
  if (live == power_held_) {
    return;
  }
  power_held_ = live;
  if (auto hold = GetVoicePowerHold()) {
    hold.Run(live);
  }
}

bool VoiceCheckpoint::Start(const Request& request,
                            const settings::VoiceSettings& config) {
  if (duty_.empty()) {
    return true;
  }
  auto result =
      request.Run("voice.acquire",
                  base::DictValue().Set("lease", lease_).Set("duty", duty_));
  if (!result) {
    return false;
  }
  if (!Accepted(result)) {
    LOG(WARNING) << "Magican helper did not acquire the selected voice duty";
    return true;
  }

  active_ = true;
  armed_on_battery_ = config.armed_on_battery;
  wake_power_available_ = AllowsBattery() || !OnBatteryPower();
  if (!surface_lease_.empty()) {
    orb_actions_.push_back(
        base::DictValue()
            .Set("action", "configure")
            .Set("leash_ms", config.orb_leash_minutes * 60'000)
            .Set("cooldown_ms", config.orb_follow_up_seconds * 1'000)
            .Set("wake_phrase", wake_phrase_));
  }
  if (wake_recovery_->data.failure) {
    OrbAction(*wake_recovery_->data.failure == StopReason::kMicrophoneLost
                  ? "microphone_lost"
                  : "session_failed");
  } else if (config.orb_enabled && wake_power_available_) {
    OrbAction("arm");
  }
  gestures_->Clear();
  if (duty_ == "ptt" || duty_ == "wake" || duty_ == "note") {
    auto factory = GetBrowserVoiceTransportFactory();
    if (factory) {
      transport_ = factory.Run();
    }
    if (!transport_ && duty_ != "wake") {
      LOG(WARNING) << "Magican Live PTT browser transport is unavailable";
    }
    ApplyTutorFocus();
  }
  if (duty_ == "wake" && !wake_phrase_.empty()) {
    // Restore only an explicit setting. The helper checks existing
    // authorization without requesting it, including after a crash.
    return ArmWake(request);
  } else if (duty_ == "speech") {
    return request
        .Run("voice.speech.status", base::DictValue().Set("lease", lease_))
        .has_value();
  }
  return true;
}

bool VoiceCheckpoint::AllowsBattery() const {
  return power_policy_ ? power_policy_->armed_on_battery() : armed_on_battery_;
}

bool VoiceCheckpoint::ArmWake(const Request& request) {
  if (duty_ != "wake" || wake_phrase_.empty() || wake_suppressed_ ||
      wake_recovery_->data.failure || !wake_power_available_ ||
      (!AllowsBattery() && OnBatteryPower())) {
    return true;
  }
  base::DictValue params =
      base::DictValue().Set("lease", lease_).Set("phrase", wake_phrase_);
  // The managed device-local copy, once installed, is the directory the
  // detector runs; without it the helper keeps its bundled fallback.
  const base::FilePath managed = Supervisor::DeviceWakeModelDirectory();
  if (!managed.empty()) {
    base::ScopedBlockingCall blocking(FROM_HERE,
                                      base::BlockingType::MAY_BLOCK);
    if (Supervisor::IsUsableWakeModelDirectory(managed)) {
      params.Set("model_dir", managed.AsUTF8Unsafe());
    }
  }
  auto result = request.Run("voice.wake.arm", std::move(params));
  if (Accepted(result)) {
    wake_armed_ = true;
  }
  if (result && !Accepted(result)) {
    const auto* error = result->payload.FindString("code");
    if (error && *error == "microphone_not_granted") {
      wake_recovery_->data.microphone_granted = false;
      RequestStop(StopReason::kMicrophoneLost);
    } else {
      RequestStop(StopReason::kSessionFailed);
    }
  }
  return result.has_value();
}

bool VoiceCheckpoint::RefreshWakePower(const Request& request) {
  if (duty_ != "wake") {
    return true;
  }
  // A live policy can turn battery arming off under a listener that started
  // while the saved value was still on. The periodic check below then
  // disarms. Turning it back on re-arms without a helper restart.
  if (AllowsBattery()) {
    if (!wake_power_available_) {
      wake_power_available_ = true;
      pending_arm_ = true;
    }
    return true;
  }
  const auto now = base::TimeTicks::Now();
  if (now < next_wake_power_check_) {
    return true;
  }
  next_wake_power_check_ = now + base::Seconds(1);
  const bool allowed = !OnBatteryPower();
  if (wake_power_available_ == allowed) {
    return true;
  }
  wake_power_available_ = allowed;
  if (allowed) {
    pending_arm_ = true;
    return true;
  }
  wake_pending_ = false;
  wake_armed_ = false;
  RequestStop(StopReason::kCancel);
  return Accepted(
      request.Run("voice.wake.disarm", base::DictValue().Set("lease", lease_)));
}

bool VoiceCheckpoint::SendGesture(VoiceGesture gesture,
                                  const SendEvent& event) {
  auto params = base::DictValue()
                    .Set("lease", lease_)
                    .Set("gesture", GestureName(gesture));
  if (gesture == VoiceGesture::kHoldStart && transport_) {
    params.Set("half_duplex", transport_->half_duplex());
  }
  return event.Run(
      {Message::Kind::kEvent, 0, "voice.gesture", std::move(params)});
}

void VoiceCheckpoint::RequestStop(StopReason reason) {
  if (duty_ == "speech") {
    speech_recording_id_.clear();
    pending_transcript_.reset();
  }
  const bool failed = reason == StopReason::kMicrophoneLost ||
                      reason == StopReason::kSessionFailed;
  if (failed && duty_ == "wake") {
    if (wake_recovery_->data.failure != StopReason::kMicrophoneLost) {
      wake_recovery_->data.failure = reason;
    }
    wake_pending_ = false;
    pending_orb_start_ = false;
    pending_arm_ = false;
    pending_disarm_ = true;
  }
  if (!pending_stop_ ||
      (failed && *pending_stop_ != StopReason::kMicrophoneLost)) {
    pending_stop_ = reason;
  }
}

void VoiceCheckpoint::RequestTransportStop() {
  RequestStop(transport_->state() == VoiceConnectionState::kIdleEnded
                  ? StopReason::kEnd
                  : StopReason::kSessionFailed);
}

bool VoiceCheckpoint::Stop(StopReason reason, const Request& request) {
  if (reason != StopReason::kEnd || duty_ == "speech") {
    pending_transcript_.reset();
  }
  speech_recording_id_.clear();
  starting_hold_.reset();
  capturing_ = false;
  switch (reason) {
    case StopReason::kCancel:
      OrbAction("cancel");
      break;
    case StopReason::kEnd:
      OrbAction("end");
      break;
    case StopReason::kMicrophoneLost:
      OrbAction("microphone_lost");
      break;
    case StopReason::kSessionFailed:
      OrbAction("session_failed");
      break;
  }
  if (transport_) {
    transport_->Close();
  }
  if (duty_ == "speech") {
    return surface_lease_.empty() ||
           Accepted(request.Run("voice.speech.cancel",
                                base::DictValue().Set("lease", lease_)));
  }
  if (duty_ == "note") {
    uploading_note_ = false;
    note_wav_.clear();
    return note_id_.empty() ||
           request
               .Run("voice.note.cancel",
                    base::DictValue()
                        .Set("lease", lease_)
                        .Set("note_id", std::exchange(note_id_, {})))
               .has_value();
  }
  // Stop is acknowledged. A saturated helper runtime must not keep holding
  // the input device after the browser has closed the transport.
  if (!Accepted(request.Run(
          "voice.gesture",
          base::DictValue().Set("lease", lease_).Set("gesture", "cancel")))) {
    return false;
  }
  if (duty_ == "wake") {
    // The cancel released the helper's input. Listening resumes only after
    // the next accepted voice.wake.arm.
    wake_armed_ = false;
    if (reason == StopReason::kCancel || reason == StopReason::kEnd) {
      pending_arm_ = true;
    }
  }
  return true;
}

void VoiceCheckpoint::OnMicrophoneStatus(std::string_view status) {
  if (duty_ != "wake" ||
      (status != "granted" && status != "missing" && status != "unknown")) {
    return;
  }
  const bool granted = status == "granted";
  const auto previous =
      std::exchange(wake_recovery_->data.microphone_granted, granted);
  if (!previous || *previous == granted) {
    return;
  }
  if (granted) {
    wake_recovery_->data.failure.reset();
    if (active_) {
      pending_arm_ = true;
      OrbAction("arm");
    }
  } else if (active_) {
    RequestStop(StopReason::kMicrophoneLost);
  }
}

bool VoiceCheckpoint::HandleGesture(VoiceGesture gesture,
                                    const Request& request,
                                    const SendEvent& event) {
  if (gesture == VoiceGesture::kCancel) {
    return Stop(StopReason::kCancel, request);
  }
  if (duty_ == "speech" && surface_lease_.empty()) {
    return true;
  }
  if (duty_ == "speech" && gesture == VoiceGesture::kHoldRelease) {
    if (!capturing_ || speech_recording_id_.empty()) {
      return true;
    }
    capturing_ = false;
    auto result = request.Run(
        "voice.speech.transcribe",
        base::DictValue()
            .Set("lease", lease_)
            .Set("recording_id", speech_recording_id_));
    if (!Accepted(result)) {
      speech_recording_id_.clear();
      pending_transcript_.reset();
    }
    return result.has_value();
  }
  if ((duty_ == "ptt" || duty_ == "note") && !transport_) {
    return true;
  }
  if (gesture == VoiceGesture::kHoldRelease) {
    if (starting_hold_.value_or(false)) {
      starting_hold_.reset();
      transport_->Close();
    }
    if (!capturing_) {
      return true;
    }
    if (duty_ == "note") {
      capturing_ = false;
      OrbAction("thinking");
      note_deadline_ = base::TimeTicks::Now() + base::Seconds(10);
      const auto result = request.Run(
          "voice.note.finish",
          base::DictValue().Set("lease", lease_).Set("note_id", note_id_));
      if (Accepted(result)) {
        transport_->NoteEvent(/*started=*/false);
      } else {
        RequestStop(StopReason::kSessionFailed);
      }
      return result.has_value();
    }
    return SendGesture(gesture, event);
  }
  if (starting_hold_.has_value() || capturing_ || !note_id_.empty() ||
      microphone_prompt_ || !gestures_->Holding()) {
    return true;
  }

  if (duty_ == "speech") {
    pending_transcript_.reset();
    if (!speech_recording_id_.empty() && !Stop(StopReason::kCancel, request)) {
      return false;
    }
  }
  auto status =
      request.Run("voice.mic.status", base::DictValue().Set("lease", lease_));
  if (!status) {
    return false;
  }
  if (!gestures_->Holding()) {
    return true;
  }
  const std::string* mic = status->payload.FindString("microphone");
  if (mic && *mic == "unknown") {
    microphone_prompt_ = true;
    auto authorize = request.Run("voice.mic.authorize",
                                 base::DictValue().Set("lease", lease_));
    if (!Accepted(authorize)) {
      microphone_prompt_ = false;
    }
    return authorize.has_value();
  }
  if (!mic || *mic != "granted") {
    return true;
  }
  if (duty_ == "speech") {
    auto id = base::Uuid::GenerateRandomV4().AsLowercaseString();
    const auto recording = request.Run(
        "voice.speech.record",
        base::DictValue().Set("lease", lease_).Set("recording_id", id));
    capturing_ = Accepted(recording);
    if (capturing_ && !pending_stop_) {
      speech_recording_id_ = std::move(id);
    }
    return recording.has_value();
  }
  BeginTransport(/*require_hold=*/true);
  return true;
}

void VoiceCheckpoint::BeginTransport(bool require_hold) {
  if (!transport_ || starting_hold_.has_value()) {
    return;
  }
  const auto start = duty_ == "note" ? VoiceStart::kNote
                     : require_hold  ? VoiceStart::kHold
                                     : VoiceStart::kWake;
  if (transport_->Begin(start, base::TimeTicks::Now() + base::Seconds(15))) {
    starting_hold_ = require_hold;
    OrbAction("hear");
    OrbAction("starting");
  }
}

bool VoiceCheckpoint::FinishTransportStart(const Request& request,
                                           const SendEvent& event) {
  if (!starting_hold_.has_value() ||
      transport_->state() != VoiceConnectionState::kReady) {
    return true;
  }
  const bool require_hold = *std::exchange(starting_hold_, std::nullopt);
  if (require_hold && !gestures_->Holding()) {
    transport_->Close();
    return true;
  }
  if (duty_ == "note") {
    note_id_ = base::Uuid::GenerateRandomV4().AsLowercaseString();
    note_wav_.clear();
    note_deadline_ = base::TimeTicks::Now() + base::Seconds(119);
    const auto response = request.Run(
        "voice.note.start",
        base::DictValue().Set("lease", lease_).Set("note_id", note_id_));
    capturing_ = Accepted(response);
    if (!capturing_) {
      RequestStop(StopReason::kSessionFailed);
    }
    if (capturing_) {
      transport_->NoteEvent(/*started=*/true);
    }
    return response.has_value();
  }
  const auto output =
      request.Run("voice.output.start", base::DictValue().Set("lease", lease_));
  if (!output) {
    return false;
  }
  if (!Accepted(output)) {
    RequestStop(StopReason::kSessionFailed);
    return true;
  }
  if (require_hold && !gestures_->Holding()) {
    transport_->Close();
    return true;
  }
  if (transport_->state() != VoiceConnectionState::kReady) {
    RequestTransportStop();
    return true;
  }
  capturing_ = true;
  return SendGesture(VoiceGesture::kHoldStart, event);
}

bool VoiceCheckpoint::MicrophoneBusy() const {
  if (capturing_ || uploading_note_ || !note_id_.empty() ||
      starting_hold_.has_value() || microphone_prompt_ || pending_stop_ ||
      gestures_->Holding()) {
    return true;
  }
  if (!transport_) {
    return false;
  }
  switch (transport_->state()) {
    case VoiceConnectionState::kStarting:
    case VoiceConnectionState::kReengaging:
    case VoiceConnectionState::kReady:
      return true;
    case VoiceConnectionState::kIdle:
    case VoiceConnectionState::kIdleEnded:
    case VoiceConnectionState::kFailed:
      return false;
  }
  return false;
}

bool VoiceCheckpoint::YieldMicrophone(const Request& request) {
  if (!active_) {
    microphone_yielded_ = true;
    return true;
  }
  if (wake_armed_) {
    auto disarmed = request.Run("voice.wake.disarm",
                                base::DictValue().Set("lease", lease_));
    if (!disarmed) {
      return false;
    }
    wake_armed_ = false;
    wake_pending_ = false;
  }
  auto released =
      request.Run("voice.release", base::DictValue().Set("lease", lease_));
  if (!released) {
    return false;
  }
  if (!Accepted(released)) {
    // The lease is still ours. Arm wake again if the disarm above landed.
    if (duty_ == "wake" && !wake_phrase_.empty() && !wake_suppressed_ &&
        !wake_recovery_->data.failure) {
      pending_arm_ = true;
    }
    return true;
  }
  active_ = false;
  if (duty_ == "speech") {
    speech_recording_id_.clear();
    pending_transcript_.reset();
  }
  microphone_yielded_ = true;
  return true;
}

bool VoiceCheckpoint::ReclaimMicrophone(const Request& request) {
  if (drop_speech_ && drop_speech_->holds_lease()) {
    return true;
  }
  if (!active_ && !duty_.empty()) {
    auto result =
        request.Run("voice.acquire",
                    base::DictValue().Set("lease", lease_).Set("duty", duty_));
    if (!result) {
      return false;
    }
    if (!Accepted(result)) {
      return true;
    }
    active_ = true;
    if (duty_ == "wake" && !wake_phrase_.empty() && !wake_suppressed_ &&
        !wake_recovery_->data.failure) {
      pending_arm_ = true;
    }
  }
  microphone_yielded_ = false;
  return true;
}

bool VoiceCheckpoint::ShareForeground(const Request& request) {
  if (!drop_speech_ || !share_microphone_ || duty_.empty()) {
    return true;
  }
  if (drop_speech_->queued() && !drop_speech_->holds_lease() &&
      !MicrophoneBusy()) {
    if (!YieldMicrophone(request)) {
      return false;
    }
  }
  if (!drop_speech_->Poll(request)) {
    return false;
  }
  if (drop_speech_->holds_lease()) {
    gestures_->Clear();
    return true;
  }
  if (microphone_yielded_ && !ReclaimMicrophone(request)) {
    return false;
  }
  return true;
}

void VoiceCheckpoint::EnableDropSpeech(base::RepeatingClosure wake) {
  // Checkpoint duties stay exclusive. Preference launches share the lease
  // with foreground dictation while the saved duty is not in a session.
  if (!duty_.empty() && !share_microphone_) {
    return;
  }
  drop_speech_ = std::make_unique<DropSpeechWorker>(std::move(wake));
}

bool VoiceCheckpoint::active() const {
  return active_ || (drop_speech_ && drop_speech_->active());
}

void VoiceCheckpoint::ApplyTutorFocus() {
  if (!ui_ || !transport_) {
    // Leave tutor_focus_ unchanged until a transport exists. A focus change
    // that arrives first is still sent when Start creates the transport.
    return;
  }
  const bool desired = ui_->tutor_focus();
  if (desired == tutor_focus_) {
    return;
  }
  tutor_focus_ = desired;
  // Focus closes assistant playback. Blur leaves the transport's own mute,
  // which follows voice.output_muted.
  Control(desired ? VoiceControl::kTutorFocus : VoiceControl::kTutorBlur);
}

bool VoiceCheckpoint::RecordingTestBlocked() const {
  if (MicrophoneBusy() || wake_armed_) {
    return true;
  }
  return drop_speech_ && drop_speech_->holds_lease();
}

void VoiceCheckpoint::CompleteRecordingTest(base::DictValue result) {
  const std::string id = std::exchange(recording_test_id_, {});
  recording_test_phase_ = RecordingTestPhase::kIdle;
  recording_test_needs_abort_ = false;
  if (!ui_) {
    return;
  }
  if (id.empty()) {
    ui_->CompleteRecordingTest(std::move(result));
    return;
  }
  ui_->CompleteRecordingTest(id, std::move(result));
}

bool VoiceCheckpoint::StopRecordingTest(const Request& request) {
  recording_test_phase_ = RecordingTestPhase::kStopping;
  auto reply = request.Run("voice.recording.test.stop",
                           base::DictValue()
                               .Set("lease", lease_)
                               .Set("test_id", recording_test_id_));
  if (recording_test_phase_ == RecordingTestPhase::kIdle) {
    return reply.has_value();
  }
  if (!reply) {
    return false;
  }
  const std::string* code = ReplyCode(reply);
  if (code && *code == "recording_test_settled") {
    CompleteRecordingTest(RecordingTestError("The recording test timed out."));
    return true;
  }
  if (code && *code == "voice_unavailable") {
    return false;
  }
  if (Accepted(reply)) {
    recording_test_deadline_ = base::TimeTicks::Now() + kRecordingTestDuration;
    return true;
  }
  // A mismatch or other refusal leaves the recorder to the abort. The
  // callback stays with this test id.
  recording_test_needs_abort_ = true;
  return true;
}

bool VoiceCheckpoint::AbortRecordingTest(const Request& request) {
  recording_test_needs_abort_ = false;
  auto reply = request.Run("voice.recording.test.abort",
                           base::DictValue()
                               .Set("lease", lease_)
                               .Set("test_id", recording_test_id_));
  if (recording_test_phase_ == RecordingTestPhase::kIdle) {
    return reply.has_value();
  }
  if (!reply) {
    return false;
  }
  const std::string* code = ReplyCode(reply);
  if (code && *code == "recording_runtime_retired") {
    // Clear() dropped the helper runtime. Completing here leaves the
    // callback finished, and the same duty acquires again before any
    // later command uses the old lease. A failed acquire ends this
    // helper attempt so the supervisor starts a fresh one.
    CompleteRecordingTest(RecordingTestError("The recording test timed out."));
    active_ = false;
    wake_armed_ = false;
    capturing_ = false;
    microphone_prompt_ = false;
    if (!ReclaimMicrophone(request) || !active_) {
      return false;
    }
    return true;
  }
  if (code && *code == "recording_test_settled") {
    CompleteRecordingTest(RecordingTestError("The recording test timed out."));
    return true;
  }
  if (Accepted(reply)) {
    // Cancel is queued in the voice runtime. The callback stays until the
    // correlated terminal event. Another test is not admitted yet.
    recording_test_phase_ = RecordingTestPhase::kAborting;
    recording_test_deadline_ = base::TimeTicks::Now() + kRecordingTestDuration;
    return true;
  }
  return false;
}

bool VoiceCheckpoint::PollRecordingTest(const Request& request) {
  if (!ui_) {
    return true;
  }
  if (recording_test_phase_ == RecordingTestPhase::kIdle) {
    std::string id = ui_->ConsumeRecordingRequest();
    if (id.empty()) {
      return true;
    }
    recording_test_id_ = std::move(id);
    if (RecordingTestBlocked()) {
      CompleteRecordingTest(RecordingTestError(kRecordingTestCollision));
      return true;
    }
    if (!active_) {
      CompleteRecordingTest(RecordingTestError(kRecordingTestUnavailable));
      return true;
    }
    if (ui_->RecordingTestExpired(recording_test_id_)) {
      CompleteRecordingTest(
          RecordingTestError("The recording test timed out."));
      return true;
    }
    // The ready event can arrive on this same call. Mark the phase first so
    // OnEvent accepts it, and leave the phase idle when that already finished.
    recording_test_phase_ = RecordingTestPhase::kRecording;
    auto reply = request.Run("voice.recording.test",
                             base::DictValue()
                                 .Set("lease", lease_)
                                 .Set("test_id", recording_test_id_));
    if (recording_test_phase_ == RecordingTestPhase::kIdle) {
      return reply.has_value();
    }
    if (!reply) {
      CompleteRecordingTest(RecordingTestError(kRecordingTestUnavailable));
      return false;
    }
    if (!Accepted(reply)) {
      const auto* code = ReplyCode(reply);
      CompleteRecordingTest(RecordingTestError(
          code && *code == "voice_busy" ? kRecordingTestCollision
                                        : kRecordingTestUnavailable));
      return true;
    }
    recording_test_deadline_ = base::TimeTicks::Now() + kRecordingTestDuration;
    return true;
  }
  if (recording_test_needs_abort_ ||
      ((recording_test_phase_ == RecordingTestPhase::kStopping ||
        recording_test_phase_ == RecordingTestPhase::kAborting) &&
       base::TimeTicks::Now() >= recording_test_deadline_)) {
    return AbortRecordingTest(request);
  }
  const bool expired = ui_->RecordingTestExpired(recording_test_id_);
  if (base::TimeTicks::Now() < recording_test_deadline_ && !expired) {
    return true;
  }
  if (recording_test_phase_ == RecordingTestPhase::kRecording) {
    return StopRecordingTest(request);
  }
  return true;
}

bool VoiceCheckpoint::Poll(const Request& request, const SendEvent& event) {
  // The visual Orb can be dragged even when Drop or another client owns the
  // microphone. Flush its accepted settings before the voice-only returns.
  if (orb_settings_) {
    const auto patch = *std::exchange(orb_settings_, std::nullopt);
    if (!settings::SaveOrbSettingsPatch(
            settings::ConfigPathForHome(base::GetHomeDir(), "macos"), patch)) {
      LOG(WARNING) << "Magican browser could not store orb settings";
    }
  }
  ApplyTutorFocus();
  if (!PollRecordingTest(request)) {
    return false;
  }
  // A live test owns the helper recorder. Gestures, wake, and foreground
  // dictation wait until the result or the timeout.
  if (recording_test_phase_ != RecordingTestPhase::kIdle) {
    return true;
  }
  if (drop_speech_ && (!share_microphone_ || duty_.empty())) {
    return drop_speech_->Poll(request);
  }
  if (!ShareForeground(request)) {
    return false;
  }
  if (drop_speech_ && drop_speech_->holds_lease()) {
    SyncPowerHold();
    return true;
  }
  if (microphone_yielded_) {
    SyncPowerHold();
    return true;
  }
  SyncPowerHold();
  if (!active_ || (duty_ != "ptt" && duty_ != "speech" && duty_ != "wake" &&
                   duty_ != "note")) {
    return PollOrb(request);
  }
  if (transport_) {
    const auto state = transport_->state();
    if (state == VoiceConnectionState::kIdleEnded ||
        state == VoiceConnectionState::kFailed) {
      RequestTransportStop();
    }
  }
  if (!RefreshWakePower(request)) {
    return false;
  }
  if (auto reason = std::exchange(pending_stop_, std::nullopt);
      reason && !Stop(*reason, request)) {
    return false;
  }
  if (std::exchange(pending_disarm_, false) && duty_ == "wake") {
    wake_armed_ = false;
    if (!Accepted(request.Run("voice.wake.disarm",
                              base::DictValue().Set("lease", lease_)))) {
      return false;
    }
  }
  if (!PollOrb(request) ||
      (std::exchange(pending_arm_, false) && !ArmWake(request))) {
    return false;
  }
  if (std::exchange(wake_pending_, false) && !pending_stop_ && !capturing_ &&
      !wake_suppressed_ && !wake_recovery_->data.failure &&
      wake_power_available_) {
    OrbAction("arm");
    BeginTransport(/*require_hold=*/false);
  }
  if (std::exchange(pending_orb_start_, false) && !pending_stop_ &&
      !capturing_ && transport_) {
    auto status =
        request.Run("voice.mic.status", base::DictValue().Set("lease", lease_));
    if (!status) {
      return false;
    }
    const auto* mic = status->payload.FindString("microphone");
    if (mic && *mic == "granted") {
      BeginTransport(/*require_hold=*/false);
    } else if (mic && *mic == "unknown" && !microphone_prompt_) {
      const auto result = request.Run("voice.mic.authorize",
                                      base::DictValue().Set("lease", lease_));
      microphone_prompt_ = Accepted(result);
      if (!result) {
        return false;
      }
    }
  }
  if (!note_id_.empty() && base::TimeTicks::Now() >= note_deadline_) {
    if (capturing_) {
      if (!HandleGesture(VoiceGesture::kHoldRelease, request, event)) {
        return false;
      }
    } else {
      RequestStop(StopReason::kSessionFailed);
    }
  }
  for (int count = 0; count < 4; ++count) {
    auto next = gestures_->Take();
    if (!next) {
      break;
    }
    if (!HandleGesture(*next, request, event)) {
      return false;
    }
  }
  if (pending_transcript_ &&
      (duty_ != "speech" || !gestures_->HasPending())) {
    auto text = std::exchange(pending_transcript_, std::nullopt);
    if (!request.Run("surface.event",
                     base::DictValue()
                         .Set("label", "magician-notch-orb")
                         .Set("lease", surface_lease_)
                         .Set("event", "orb://caption")
                         .Set("payload", base::DictValue()
                                             .Set("role", "user")
                                             .Set("speaker_name", "You")
                                             .Set("text", std::move(*text))
                                             .Set("final_caption", true)))) {
      return false;
    }
  }
  if (!transport_) {
    return true;
  }
  if (!FinishTransportStart(request, event)) {
    return false;
  }
  for (int count = 0; count < 4; ++count) {
    auto next = transport_->TakeOutput();
    if (!next) {
      break;
    }
    const char* method = nullptr;
    base::DictValue params;
    params.Set("lease", lease_);
    switch (next->kind) {
      case VoiceOutput::Kind::kBegin:
        OrbAction("speaking");
        method = "voice.output.begin";
        break;
      case VoiceOutput::Kind::kPcm:
        method = "voice.output.audio";
        if (next->data.empty() || next->data.size() > 28'000) {
          RequestStop(StopReason::kSessionFailed);
          return true;
        }
        params.Set("pcm", std::move(next->data));
        break;
      case VoiceOutput::Kind::kEnd:
        OrbAction("park");
        method = "voice.output.end";
        break;
      case VoiceOutput::Kind::kClear:
        method = "voice.output.clear";
        break;
      case VoiceOutput::Kind::kTranscript:
        uploading_note_ = false;
        note_id_.clear();
        OrbAction("end");
        if (!surface_lease_.empty()) {
          pending_transcript_ = std::move(next->data);
        }
        continue;
    }
    auto reply = request.Run(method, std::move(params));
    if (!reply) {
      return false;
    }
    if (!Accepted(reply)) {
      RequestStop(StopReason::kSessionFailed);
      break;
    }
  }
  return true;
}

void VoiceCheckpoint::OrbAction(std::string_view action) {
  if (surface_lease_.empty() || orb_actions_.size() >= 12) {
    return;
  }
  auto body = base::DictValue().Set("action", action);
  if (action == "hear") {
    body.Set("phrase", wake_phrase_);
  }
  orb_actions_.push_back(std::move(body));
}

bool VoiceCheckpoint::PollOrb(const Request& request) {
  if (surface_lease_.empty()) {
    return true;
  }
  const auto now = base::TimeTicks::Now();
  if (now >= next_orb_tick_) {
    next_orb_tick_ = now + base::Seconds(1);
    OrbAction("tick");
  }
  if (!pause_deadline_.is_null() && now >= pause_deadline_) {
    pause_deadline_ = {};
    wake_suppressed_ = false;
    pending_arm_ = true;
    OrbAction("resume");
  }
  for (int i = 0; i < 4 && !orb_actions_.empty(); ++i) {
    auto action = std::move(orb_actions_.front());
    orb_actions_.pop_front();
    auto reply = request.Run("surface.orb.transition",
                             base::DictValue()
                                 .Set("label", "magician-notch-orb")
                                 .Set("lease", surface_lease_)
                                 .Set("transition", std::move(action)));
    if (!reply) {
      return false;
    }
  }
  return true;
}

bool VoiceCheckpoint::CanTalkFromOrbTray() const {
  return active_ && transport_ && !microphone_yielded_ && !pending_stop_ &&
         !capturing_;
}

bool VoiceCheckpoint::OwnsOrbWake() const {
  return active_ && duty_ == "wake";
}

void VoiceCheckpoint::OnOrbControl(std::string_view command,
                                   const base::DictValue& payload) {
  if (command == "orb_dock_placement" || command == "orb_reset_home") {
    if (!orb_settings_) {
      orb_settings_.emplace();
    }
    orb_settings_->dock_y = payload.FindDouble("dock_y");
    orb_settings_->reset_placement = command == "orb_reset_home";
  } else if (command == "orb_cancel_conversation" ||
             command == "end_live_ptt") {
    RequestStop(StopReason::kCancel);
  } else if (command == "orb_start_conversation") {
    pending_orb_start_ = true;
  } else if (command == "orb_disarm" || command == "orb_pause_one_hour") {
    pending_orb_start_ = false;
    const bool pause = command == "orb_pause_one_hour";
    RequestStop(StopReason::kCancel);
    if (pause) {
      wake_pending_ = false;
      pending_arm_ = false;
      pending_disarm_ = wake_suppressed_ = true;
    }
    pause_deadline_ =
        pause ? base::TimeTicks::Now() + base::Hours(1) : base::TimeTicks();
    if (!pause) {
      if (!orb_settings_) {
        orb_settings_.emplace();
      }
      orb_settings_->enabled = false;
    }
    OrbAction(pause ? "pause" : "disarm");
  } else if (command == "orb_rearm" || command == "orb_resume") {
    pause_deadline_ = {};
    wake_suppressed_ = false;
    wake_recovery_->data.failure.reset();
    pending_arm_ = true;
    if (command == "orb_rearm") {
      if (!orb_settings_) {
        orb_settings_.emplace();
      }
      orb_settings_->enabled = true;
    }
    OrbAction(command == "orb_resume" ? "resume" : "arm");
  } else if (command == "toggle_live_ptt_mute") {
    input_muted_ = !input_muted_;
    Control(input_muted_ ? VoiceControl::kMuteInput
                         : VoiceControl::kUnmuteInput);
  } else if (command == "toggle_voice_output_mute") {
    if (const auto document = settings::ReadConfigFile(
            settings::ConfigPathForHome(base::GetHomeDir(), "macos"))) {
      if (const auto config = settings::ReadVoiceSettings(*document)) {
        output_muted_ = config->output_muted;
      }
    }
    output_muted_ =
        !(orb_settings_ ? orb_settings_->output_muted.value_or(output_muted_)
                        : output_muted_);
    if (!orb_settings_) {
      orb_settings_.emplace();
    }
    orb_settings_->output_muted = output_muted_;
    Control(output_muted_ ? VoiceControl::kMuteOutput
                          : VoiceControl::kUnmuteOutput);
  } else if (command == "interrupt_live_ptt") {
    Control(VoiceControl::kInterrupt);
  }
}

void VoiceCheckpoint::Control(VoiceControl control) {
  if (transport_) {
    transport_->Control(control);
  }
}

void VoiceCheckpoint::ReceiveNoteChunk(const base::DictValue& payload) {
  const auto* id = payload.FindString("note_id");
  if (capturing_ || uploading_note_ || note_id_.empty() || !id ||
      *id != note_id_) {
    return;
  }
  const auto offset = payload.FindInt("offset");
  const auto* encoded = payload.FindString("wav");
  const auto done = payload.FindBool("done");
  std::string part;
  if (!offset || *offset < 0 ||
      static_cast<size_t>(*offset) != note_wav_.size() || !encoded ||
      encoded->size() > kVoiceNoteChunkBytes / 3 * 4 ||
      !base::Base64Decode(*encoded, &part) || part.empty() ||
      part.size() > kMaxVoiceNoteBytes - note_wav_.size() ||
      !done.has_value()) {
    RequestStop(StopReason::kSessionFailed);
    return;
  }
  note_wav_.append(part);
  if (*done) {
    uploading_note_ = transport_->SubmitNote(std::exchange(note_wav_, {}));
    note_deadline_ = base::TimeTicks::Now() + base::Seconds(122);
    if (!uploading_note_) {
      RequestStop(StopReason::kSessionFailed);
    }
  }
}

void VoiceCheckpoint::OnEvent(const Message& message) {
  if (message.name == "tutor.coach.action") {
    const std::string* owner = message.payload.FindString("owner");
    const std::string* draw_lease = message.payload.FindString("lease");
    if (owner && (*owner == "tutor" || *owner == "stage") && draw_lease &&
        IsCurrentDrawSurfaceLease(*draw_lease)) {
      content::GetUIThreadTaskRunner({})->PostTask(
          FROM_HERE,
          base::BindOnce(&helpers::DispatchTutorCoachAction,
                         message.payload.Clone()));
    }
    return;
  }
  if (message.name == "voice.tutor.focus") {
    if (ui_) {
      const std::string* owner = message.payload.FindString("owner");
      const std::string* draw_lease = message.payload.FindString("lease");
      const std::optional<bool> active = message.payload.FindBool("active");
      if (owner && (*owner == "tutor" || *owner == "stage") && draw_lease &&
          ValidSurfaceLease(*draw_lease) && active.has_value()) {
        ui_->SetDrawTutorFocus(*active, *draw_lease);
      }
    }
    return;
  }
  if (drop_speech_) {
    drop_speech_->OnEvent(message);
    if (!share_microphone_) {
      return;
    }
  }
  const std::string* lease = message.payload.FindString("lease");
  if (message.name == "voice.recording.test") {
    const std::string* test_id = message.payload.FindString("test_id");
    if (lease && *lease == lease_ && test_id &&
        *test_id == recording_test_id_ &&
        recording_test_phase_ != RecordingTestPhase::kIdle) {
      if (message.payload.FindBool("cancelled").value_or(false)) {
        CompleteRecordingTest(
            RecordingTestError("The recording test timed out."));
        return;
      }
      base::DictValue result;
      result.Set("ok", true);
      if (const auto bytes = message.payload.FindInt("audio_bytes")) {
        result.Set("audio_bytes", *bytes);
      }
      result.Set("playback_ok",
                 message.payload.FindBool("playback_ok").value_or(false));
      if (const auto* error = message.payload.FindString("playback_error")) {
        result.Set("playback_error", *error);
      }
      CompleteRecordingTest(std::move(result));
    }
    return;
  }
  if (message.name == "voice.orb.control") {
    const auto* command = message.payload.FindString("command");
    if (lease && !surface_lease_.empty() && *lease == surface_lease_ &&
        command) {
      OnOrbControl(*command, message.payload);
    }
    return;
  }
  if (!active_ || !lease || *lease != lease_) {
    return;
  }
  if (message.name == "voice.permission") {
    const std::string* target = message.payload.FindString("target");
    if (target && *target == "microphone") {
      microphone_prompt_ = false;
      if (const auto* status = message.payload.FindString("status")) {
        OnMicrophoneStatus(*status);
      }
    }
  } else if (duty_ == "wake" && !wake_phrase_.empty() && !wake_suppressed_ &&
             !wake_recovery_->data.failure && wake_power_available_ &&
             message.name == "voice.wake") {
    VLOG(1) << "Magican helper detected the configured wake phrase";
    wake_pending_ = true;
  } else if (duty_ == "note" && message.name == "voice.note.chunk") {
    ReceiveNoteChunk(message.payload);
  } else if (duty_ == "speech" &&
             (message.name == "voice.transcript" ||
              message.name == "voice.error")) {
    const auto* id = message.payload.FindString("recording_id");
    if (speech_recording_id_.empty() || !id || *id != speech_recording_id_) {
      return;
    }
    if (message.name == "voice.error") {
      capturing_ = false;
      speech_recording_id_.clear();
      return;
    }
    if (capturing_) {
      return;
    }
    speech_recording_id_.clear();
    const auto* transcript = message.payload.FindString("transcript");
    if (!surface_lease_.empty() && transcript &&
        transcript->size() <= 8 * 1024) {
      pending_transcript_ = *transcript;
    }
  } else if (message.name == "voice.error" && (transport_ || duty_ == "wake")) {
    const auto* code = message.payload.FindString("code");
    if (code && *code == "capture_ended") {
      RequestStop(StopReason::kEnd);
    } else if (code &&
               (*code == "microphone_lost" || *code == "device_unavailable" ||
                *code == "microphone_not_granted")) {
      RequestStop(StopReason::kMicrophoneLost);
    } else {
      RequestStop(StopReason::kSessionFailed);
    }
  } else if (message.name == "voice.state" && capturing_ && transport_) {
    const auto* state = message.payload.FindString("state");
    if (state && (*state == "capturing" || *state == "recording")) {
      OrbAction("listening");
    } else if (state && *state == "released") {
      OrbAction("thinking");
      capturing_ = false;
      if (!transport_->Release(base::TimeTicks::Now() + kVoiceIo)) {
        RequestTransportStop();
      }
    }
  } else if (message.name == "voice.audio" && capturing_ && transport_) {
    const auto* pcm = message.payload.FindString("pcm");
    if (!pcm || pcm->empty() || pcm->size() > 1'280 ||
        !transport_->SendAudio(*pcm, base::TimeTicks::Now() + kVoiceIo)) {
      capturing_ = false;
      RequestTransportStop();
    }
  }
}

}  // namespace magican::helpers
