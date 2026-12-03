// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_VOICE_CHECKPOINT_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_VOICE_CHECKPOINT_H_

#include <deque>
#include <memory>
#include <optional>
#include <string>

#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/synchronization/lock.h"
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

// Worker-owned state for one opt-in duty and one signed helper connection.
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
                  scoped_refptr<WakeRecovery> wake_recovery);
  ~VoiceCheckpoint();

  bool Start(const Request& request, const settings::VoiceSettings& config);
  bool Poll(const Request& request, const SendEvent& event);
  void OnEvent(const Message& message);
  void OnMicrophoneStatus(std::string_view status);
  void Control(VoiceControl control);
  bool active() const;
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
  bool armed_on_battery_ = true;
  bool wake_power_available_ = true;
  base::TimeTicks next_wake_power_check_;
  bool pending_disarm_ = false;
  bool pending_arm_ = false;
  bool input_muted_ = false;
  bool output_muted_ = false;
  std::optional<settings::OrbSettingsPatch> orb_settings_;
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
