// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_VOICE_BROKER_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_VOICE_BROKER_H_

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/time/time.h"

namespace magican::helpers {

enum class VoiceGesture { kHoldStart, kHoldRelease, kCancel };
enum class VoiceStart { kHold, kWake, kNote };
enum class VoiceControl {
  kMuteInput,
  kUnmuteInput,
  kInterrupt,
  kMuteOutput,
  kUnmuteOutput,
  kTutorFocus,
  kTutorBlur
};
enum class VoiceConnectionState {
  kIdle,
  kStarting,
  kReengaging,
  kReady,
  kIdleEnded,
  kFailed
};

struct VoiceOutput {
  enum class Kind { kBegin, kPcm, kEnd, kClear, kTranscript };
  Kind kind;
  std::string data;
};

// Match the control protocol's two playback-ending envelopes.
bool ShouldClearVoicePlayback(std::string_view kind,
                              std::optional<bool> interrupted);

// A recoverable provider error leaves the live session up. A missing or
// false flag ends it, and so does `session.ended`. Kind `error` uses the
// same flag as `session.error`.
bool VoiceEventEndsSession(std::string_view kind,
                           std::optional<bool> recoverable);

// Connection-owned deadlines. Only semantic events affect continuous voice;
// a held PTT session has no deadline until release.
class VoiceIdleTimer {
 public:
  VoiceIdleTimer(VoiceStart start, base::TimeDelta orb_follow_up);
  void Ready(base::TimeTicks now);
  void SetSpeechActive(bool active, base::TimeTicks now);
  void SetOutputActive(bool active, base::TimeTicks now);
  void HoldEngaged();
  void HoldReleased(base::TimeTicks now);
  bool Expired(base::TimeTicks now) const;

 private:
  void UpdateQuietDeadline(base::TimeTicks now);

  const VoiceStart start_;
  const base::TimeDelta orb_follow_up_;
  bool ready_ = false;
  bool speech_active_ = false;
  bool output_active_ = false;
  base::TimeTicks deadline_;
};

enum class BrowserVoiceOperation {
  kStartSession,
  kSessionEvent,
  kHeartbeat,
  kEndSession,
  kControlSocket,
  kVoiceNote,
  kVoiceNoteEvent,
  kReadDefaultThread,
  kCreateDefaultThread,
};

struct BrowserVoiceEndpoint {
  std::string_view method;
  std::string path;
};

// For use by the browser's band 3 provider, with its own server-issued ID.
// The path is resolved against the selected engine inside the browser.
std::optional<BrowserVoiceEndpoint> GetBrowserVoiceEndpoint(
    BrowserVoiceOperation operation,
    std::string_view session_id = {});

// Browser-only interface implemented by the selected-engine band 3 provider.
// Begin starts the existing voice session and opens its own control WebSocket.
// The provider owns the session ID, allowlisted endpoints and credentials.
// SendAudio takes bounded PCM16 at 24 kHz. Close ends the session and socket.
// No method receives a URL, header, credential or account from the helper.
class BrowserVoiceTransport {
 public:
  virtual ~BrowserVoiceTransport() = default;
  virtual bool Begin(VoiceStart start, base::TimeTicks deadline) = 0;
  virtual VoiceConnectionState state() const = 0;
  virtual bool half_duplex() const = 0;
  virtual void Control(VoiceControl control) = 0;
  virtual void NoteEvent(bool started) = 0;
  virtual bool SubmitNote(std::string wav) = 0;
  // PCM from the helper is base64-encoded on the signed channel only.
  virtual bool SendAudio(std::string_view pcm, base::TimeTicks deadline) = 0;
  virtual bool Release(base::TimeTicks deadline) = 0;
  virtual std::optional<VoiceOutput> TakeOutput() = 0;
  virtual void Close() = 0;
};

using BrowserVoiceTransportFactory =
    base::RepeatingCallback<std::unique_ptr<BrowserVoiceTransport>()>;

// Register at browser startup. It is invoked on the supervisor's worker.
void RegisterBrowserVoiceTransportFactory(BrowserVoiceTransportFactory factory);
BrowserVoiceTransportFactory GetBrowserVoiceTransportFactory();

// Desktop held a power assertion while the orb's session ran
// (orb_window.rs:3098-3110). Register at browser startup. It is invoked on
// the supervisor's worker each time a voice session starts or stops holding
// the Mac awake, and never twice in a row with the same value.
using VoicePowerHold = base::RepeatingCallback<void(bool held)>;
void RegisterVoicePowerHold(VoicePowerHold hold);
VoicePowerHold GetVoicePowerHold();

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_VOICE_BROKER_H_
