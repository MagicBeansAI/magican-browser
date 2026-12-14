// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_TAB_AUDIO_CAPTURE_SESSION_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_TAB_AUDIO_CAPTURE_SESSION_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/gtest_prod_util.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/magican/everyday_magic/tab_audio_pcm.h"
#include "media/audio/audio_input_device.h"
#include "media/base/audio_capturer_source.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "url/gurl.h"

namespace content {
class WebContents;
}

namespace magican::em {

class EmProfileService;

// One explicit "Listen to this tab" capture. Owns a per-WebContents loopback
// stream (never desktop/ScreenCaptureKit audio) and pushes 16 kHz mono PCM16
// chunks into the engine's `capture: "client"` meeting session, whose
// transcript flows through meeting_transcript_sink.rs into Quick chat.
// UI thread owns lifecycle; CaptureCallback fires on the audio thread.
class TabAudioCaptureSession final
    : public base::RefCounted<TabAudioCaptureSession>,
      public media::AudioCapturerSource::CaptureCallback {
 public:
  enum class State { kStarting, kRecording, kPaused, kStopped };

  using StateCallback = base::RepeatingCallback<void(State)>;

  TabAudioCaptureSession();
  TabAudioCaptureSession(const TabAudioCaptureSession&) = delete;
  TabAudioCaptureSession& operator=(const TabAudioCaptureSession&) = delete;

  // Starts a pending /listen request that can outlive EmTabHelper's handle.
  static scoped_refptr<TabAudioCaptureSession> Create();

  // Requires an HTTP(S) tab and a current loopback caller on `service`.
  // Returns false without starting anything when admission fails.
  bool Start(content::WebContents* contents,
             scoped_refptr<EmProfileService> service,
             StateCallback on_state);
  void Pause();
  void Resume();
  void Stop();
  bool IsPaused() const { return state_ == State::kPaused; }
  bool IsActive() const { return state_ != State::kStopped; }
  std::optional<std::pair<std::string, std::string>> ActiveMeeting() const;

  // media::AudioCapturerSource::CaptureCallback (audio thread):
  void Capture(const media::AudioBus* audio_source,
               base::TimeTicks audio_capture_time,
               const media::AudioGlitchInfo& glitch_info,
               double volume) override;
  void OnCaptureError(media::AudioCapturerSource::ErrorCode code,
                      const std::string& message) override;
  void OnCaptureMuted(bool is_muted) override;

 private:
  FRIEND_TEST_ALL_PREFIXES(TabAudioCaptureSessionTest,
                           OnlyQueuesPcmForTheCurrentAudioInterval);

  void OnPcmChunk(uint64_t interval, std::vector<uint8_t> chunk);
  void OnAudioError(uint64_t generation);
  void FlushChunks();
  void StartMeetingSession();
  void OnMeetingStarted(uint64_t generation,
                        network::SimpleURLLoader* loader,
                        std::optional<std::string> body);
  void OnChunkPushed(uint64_t generation,
                     network::SimpleURLLoader* loader,
                     std::optional<std::string> body);
  void PostControl(const char* suffix);
  void Fail();
  void EraseLoader(network::SimpleURLLoader* loader);

 private:
  friend class base::RefCounted<TabAudioCaptureSession>;
  ~TabAudioCaptureSession() override;

  SEQUENCE_CHECKER(sequence_checker_);
  scoped_refptr<base::SequencedTaskRunner> ui_runner_;
  base::WeakPtr<TabAudioCaptureSession> ui_weak_self_;
  // Monotonic audio interval fence, bumped on Start/Pause/Resume/Stop.
  // Distinct from `generation_`, which fences the engine session lifetime.
  std::atomic<uint64_t> audio_interval_{0};
  std::atomic<bool> capturing_{false};
  // Audio-thread only; joined synchronously by device_->Stop() on Pause/Stop.
  std::vector<uint8_t> audio_thread_pcm_;
  scoped_refptr<EmProfileService> service_;
  StateCallback on_state_;
  State state_ = State::kStopped;
  GURL page_url_;
  std::string title_;
  std::string session_id_;
  std::string thread_id_;
  GURL meeting_engine_;
  std::string meeting_principal_;
  std::string meeting_workspace_;
  std::string upload_token_;
  uint64_t generation_ = 0;
  uint64_t seq_ = 0;
  bool upload_in_flight_ = false;
  std::vector<std::vector<uint8_t>> queued_chunks_;
  scoped_refptr<media::AudioInputDevice> device_;
  std::vector<std::unique_ptr<network::SimpleURLLoader>> loaders_;
  base::WeakPtrFactory<TabAudioCaptureSession> weak_factory_{this};
};

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_TAB_AUDIO_CAPTURE_SESSION_H_
