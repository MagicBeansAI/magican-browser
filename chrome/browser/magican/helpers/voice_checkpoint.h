// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_VOICE_CHECKPOINT_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_VOICE_CHECKPOINT_H_

#include <atomic>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/synchronization/lock.h"
#include "base/time/time.h"
#include "chrome/browser/magican/helpers/voice_broker.h"
#include "chrome/browser/magican/helpers/wire.h"
#include "chrome/browser/magican/settings/settings_document.h"

namespace magican::helpers {

class DropSpeechWorker;

class GestureQueue : public base::RefCountedThreadSafe<GestureQueue> {
 public:
  GestureQueue();
  void Push(VoiceGesture event);
  std::optional<VoiceGesture> Take();
  void Clear();
  bool Holding();
  bool HasPending();

 private:
  friend class base::RefCountedThreadSafe<GestureQueue>;
  ~GestureQueue();
  base::Lock lock_;
  std::deque<VoiceGesture> queued_ GUARDED_BY(lock_);
  bool holding_ GUARDED_BY(lock_) = false;
};

// Shared by successive attempts of one supervisor. Only its worker reads or
// changes the state, so a helper restart cannot clear a wake fault.
enum class VoiceStopReason { kCancel, kEnd, kMicrophoneLost, kSessionFailed };
struct WakeRecoveryState {
  std::optional<bool> microphone_granted;
  std::optional<VoiceStopReason> failure;
};
using WakeRecovery = base::RefCountedData<WakeRecoveryState>;

// Live wake power policy for one supervisor. The UI sequence writes it when
// the saved file changes. The worker reads it, so a battery toggle disarms
// wake without restarting the helper.
class VoicePowerPolicy : public base::RefCountedThreadSafe<VoicePowerPolicy> {
 public:
  VoicePowerPolicy();

  bool armed_on_battery() const {
    return armed_.load(std::memory_order_acquire);
  }
  void SetArmedOnBattery(bool armed) {
    armed_.store(armed, std::memory_order_release);
  }

 private:
  friend class base::RefCountedThreadSafe<VoicePowerPolicy>;
  ~VoicePowerPolicy() = default;
  std::atomic<bool> armed_{true};
};

// Requests from the settings page. The UI sequence posts them. The helper
// worker drains them. One recording test is outstanding at a time.
class VoiceUiBridge : public base::RefCountedThreadSafe<VoiceUiBridge> {
 public:
  using RecordingDone = base::OnceCallback<void(base::DictValue)>;

  VoiceUiBridge();
  // Settings mute. Independent of a draw-overlay narration lease.
  void SetTutorFocus(bool active);
  // Draw owner `tutor` or `stage`. A blur for a different lease is ignored.
  void SetDrawTutorFocus(bool active, std::string_view lease);
  void ClearDrawTutorFocus();
  // True when either the settings bit or a draw lease holds focus.
  bool tutor_focus() const;

  // The worker publishes readiness only after the authenticated helper
  // accepts the configured voice duty. The UI also checks the local tap.
  void SetVoiceShortcutReady(bool ready);
  bool VoiceShortcutActive(bool tap_active) const;

  bool RecordingTestOutstanding() const;
  // False when a test is already waiting for its result. The callback
  // stays with the caller in that case. `id` receives the minted test id.
  bool BeginRecordingTest(RecordingDone* done, std::string* id);
  // UI timeout. Leaves the callback in place and marks this id expired.
  void ExpireRecordingTest(const std::string& id);
  bool RecordingTestExpired(const std::string& id) const;
  // Worker. The minted id once, or empty when nothing is waiting.
  std::string ConsumeRecordingRequest();
  // No-op when `id` is not the outstanding test.
  void CompleteRecordingTest(const std::string& id, base::DictValue result);
  // Shutdown. Completes whatever callback is still outstanding.
  void CompleteRecordingTest(base::DictValue result);

 private:
  friend class base::RefCountedThreadSafe<VoiceUiBridge>;
  ~VoiceUiBridge();

  std::atomic<bool> settings_focus_{false};
  std::atomic<bool> voice_shortcut_ready_{false};
  mutable base::Lock lock_;
  bool draw_focus_ GUARDED_BY(lock_) = false;
  std::string draw_focus_lease_ GUARDED_BY(lock_);
  bool recording_requested_ GUARDED_BY(lock_) = false;
  bool recording_expired_ GUARDED_BY(lock_) = false;
  std::string recording_test_id_ GUARDED_BY(lock_);
  RecordingDone recording_done_ GUARDED_BY(lock_);
};

// Worker-owned state for one opt-in duty and one signed helper connection.
// `share_microphone` is the ordinary preference launch: foreground Welcome
// and Lite dictation can borrow the helper lease while this duty is not in
// a session. An explicit checkpoint duty leaves the flag false and keeps
// the microphone exclusive.
class VoiceCheckpoint {
 public:
  using Request =
      base::RepeatingCallback<std::optional<Message>(std::string,
                                                     base::DictValue)>;
  using SendEvent = base::RepeatingCallback<bool(Message)>;

  VoiceCheckpoint(std::string duty,
                  std::string wake_phrase,
                  scoped_refptr<GestureQueue> gestures,
                  std::string surface_lease,
                  scoped_refptr<WakeRecovery> wake_recovery,
                  bool share_microphone = false,
                  scoped_refptr<VoicePowerPolicy> power_policy = nullptr,
                  scoped_refptr<VoiceUiBridge> ui = nullptr);
  ~VoiceCheckpoint();

  bool Start(const Request& request, const settings::VoiceSettings& config);
  bool Poll(const Request& request, const SendEvent& event);
  void OnEvent(const Message& message);
  // Clears both tutor-focus bits. The next helper connection starts unmuted.
  void ReleaseTutorFocus();
  void OnMicrophoneStatus(std::string_view status);
  void Control(VoiceControl control);
  bool active() const;
  bool CanTalkFromOrbTray() const;
  bool OwnsOrbWake() const;
  void EnableDropSpeech(base::RepeatingClosure wake);

 private:
  using StopReason = VoiceStopReason;

  void RequestStop(StopReason reason);
  bool Stop(StopReason reason, const Request& request);
  void RequestTransportStop();
  bool HandleGesture(VoiceGesture gesture,
                     const Request& request,
                     const SendEvent& event);
  bool ArmWake(const Request& request);
  bool RefreshWakePower(const Request& request);
  bool AllowsBattery() const;
  bool MicrophoneBusy() const;
  bool YieldMicrophone(const Request& request);
  bool ReclaimMicrophone(const Request& request);
  bool ShareForeground(const Request& request);
  void ApplyTutorFocus();
  bool PollRecordingTest(const Request& request);
  bool StopRecordingTest(const Request& request);
  bool AbortRecordingTest(const Request& request);
  bool RecordingTestBlocked() const;
  void CompleteRecordingTest(base::DictValue result);
  bool SendGesture(VoiceGesture gesture, const SendEvent& event);
  void BeginTransport(bool require_hold);
  bool FinishTransportStart(const Request& request, const SendEvent& event);
  void ReceiveNoteChunk(const base::DictValue& payload);
  void OnOrbControl(std::string_view command, const base::DictValue& payload);
  void OrbAction(std::string_view action);
  bool PollOrb(const Request& request);
  // Holds the Mac awake while the helper listens for the wake phrase or the
  // browser transport has a live session, as Desktop held its orb assertion
  // while the orb window was open.
  void SyncPowerHold();

  std::string duty_;
  std::string wake_phrase_;
  std::string lease_;
  scoped_refptr<GestureQueue> gestures_;
  std::unique_ptr<BrowserVoiceTransport> transport_;
  bool active_ = false;
  std::optional<bool> starting_hold_;
  bool capturing_ = false;
  bool microphone_prompt_ = false;
  std::optional<StopReason> pending_stop_;
  bool wake_pending_ = false;
  const std::string surface_lease_;
  base::TimeTicks next_orb_tick_;
  base::TimeTicks pause_deadline_;
  std::deque<base::DictValue> orb_actions_;
  bool pending_orb_start_ = false;
  bool wake_suppressed_ = false;
  const scoped_refptr<WakeRecovery> wake_recovery_;
  const bool share_microphone_;
  const scoped_refptr<VoicePowerPolicy> power_policy_;
  const scoped_refptr<VoiceUiBridge> ui_;
  bool tutor_focus_ = false;
  enum class RecordingTestPhase { kIdle, kRecording, kStopping, kAborting };
  RecordingTestPhase recording_test_phase_ = RecordingTestPhase::kIdle;
  std::string recording_test_id_;
  bool recording_test_needs_abort_ = false;
  base::TimeTicks recording_test_deadline_;
  bool armed_on_battery_ = true;
  bool microphone_yielded_ = false;
  bool wake_power_available_ = true;
  base::TimeTicks next_wake_power_check_;
  bool pending_disarm_ = false;
  bool pending_arm_ = false;
  bool input_muted_ = false;
  bool output_muted_ = false;
  std::optional<settings::OrbSettingsPatch> orb_settings_;
  std::string speech_recording_id_;
  std::optional<std::string> pending_transcript_;
  std::string note_id_;
  std::string note_wav_;
  base::TimeTicks note_deadline_;
  bool uploading_note_ = false;
  // Set by an accepted voice.wake.arm, cleared by each disarm or stop.
  bool wake_armed_ = false;
  bool power_held_ = false;
  std::unique_ptr<DropSpeechWorker> drop_speech_;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_VOICE_CHECKPOINT_H_
