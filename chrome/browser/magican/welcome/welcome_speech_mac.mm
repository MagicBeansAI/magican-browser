// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_speech_mac.h"

#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>
#include <IOKit/hidsystem/IOLLEvent.h>

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/thread_pool.h"
#include "base/timer/timer.h"
#include "base/uuid.h"
#include "chrome/browser/magican/helpers/drop_speech.h"
#include "chrome/browser/magican/helpers/host_speech_bridge.h"
#include "chrome/browser/magican/welcome/welcome_constants.h"
#include "chrome/browser/magican/welcome/welcome_window.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/gfx/native_ui_types.h"
#include "url/gurl.h"

namespace magican::welcome {
namespace {

constexpr auto kOptionHold = base::Milliseconds(420);
constexpr unsigned short kLeftOption = 58;
constexpr size_t kMaxTranscriptBytes = 8192;
constexpr size_t kMaxPreviewEncodedBytes = 2 * 1024 * 1024;
constexpr size_t kMaxPreviewVoices = 4;

std::optional<base::DictValue> WaitForSpeech(
    scoped_refptr<helpers::HostSpeechJob> job) {
  if (!job->Wait(base::Seconds(15))) {
    job->Cancel();
    return std::nullopt;
  }
  auto reply = job->TakeReply();
  if (reply.status != 200 ||
      reply.body.size() > kMaxPreviewEncodedBytes + 4096) {
    return std::nullopt;
  }
  return base::JSONReader::ReadDict(reply.body, base::JSON_PARSE_RFC);
}

}  // namespace

struct WelcomeSpeech::State : public content::WebContentsObserver {
  State(content::WebContents* contents, Emit emit)
      : WebContentsObserver(contents), emit(std::move(emit)) {
    const auto weak = weak_factory.GetWeakPtr();
    monitor = [NSEvent
        addLocalMonitorForEventsMatchingMask:NSEventMaskFlagsChanged |
                                             NSEventMaskKeyDown
                                     handler:^NSEvent*(NSEvent* event) {
                                       if (weak) {
                                         weak->OnKey(event);
                                       }
                                       return event;
                                     }];
    resign = [NSNotificationCenter.defaultCenter
        addObserverForName:NSWindowDidResignKeyNotification
                    object:nil
                     queue:nil
                usingBlock:^(NSNotification* notification) {
                  if (weak && notification.object == weak->Window()) {
                    weak->Interrupt();
                  }
                }];
  }

  ~State() override {
    Reset();
    if (monitor) {
      [NSEvent removeMonitor:monitor];
    }
    if (resign) {
      [NSNotificationCenter.defaultCenter removeObserver:resign];
    }
  }

  NSWindow* Window() const {
    return web_contents()
               ? web_contents()->GetTopLevelNativeWindow().GetNativeNSWindow()
               : nil;
  }

  bool Foreground() const {
    if (!web_contents() || !IsPackagedWelcomeWindow(*web_contents()) ||
        web_contents()->GetVisibility() != content::Visibility::VISIBLE ||
        ![NSApp isActive] || ![Window() isKeyWindow]) {
      return false;
    }
    const auto* frame = web_contents()->GetPrimaryMainFrame();
    return frame && frame->IsActive() &&
           (frame->GetLastCommittedURL() == GURL(kWelcomeUrl) ||
            frame->GetLastCommittedURL() == GURL(kWelcomeImportResumeUrl));
  }

  void OnKey(NSEvent* event) {
    if (target_id.empty()) {
      return;
    }
    const NSUInteger flags = event.modifierFlags;
    if (!Foreground() || (event.window && event.window != Window()) ||
        event.type == NSEventTypeKeyDown || event.keyCode != kLeftOption ||
        (flags & (NSEventModifierFlagCommand | NSEventModifierFlagControl |
                  NSEventModifierFlagShift | NX_DEVICERALTKEYMASK))) {
      CancelOption();
      return;
    }
    const bool down = (flags & NX_DEVICELALTKEYMASK) != 0;
    if (down == option_down) {
      return;
    }
    option_down = down;
    if (down) {
      hold.Start(FROM_HERE, kOptionHold,
                 base::BindOnce(&State::OnHold, weak_factory.GetWeakPtr()));
    } else {
      hold.Stop();
      if (std::exchange(option_started, false)) {
        Release();
      }
    }
  }

  void OnHold() {
    if (option_down) {
      option_started = Start();
    }
  }

  void CancelOption() {
    option_down = false;
    hold.Stop();
    if (std::exchange(option_started, false)) {
      Cancel();
    }
  }

  bool Start() {
    if (target_id.empty() || capture || !Foreground()) {
      return false;
    }
    StopPreview();
    capture_id = base::Uuid::GenerateRandomV4().AsLowercaseString();
    capture = helpers::BeginDropSpeech(base::BindOnce(
        &State::Complete, weak_factory.GetWeakPtr(), capture_id));
    if (!capture) {
      Report("unavailable");
      capture_id.clear();
      return false;
    }
    Report("listening");
    return true;
  }

  void Release() {
    if (!capture || released) {
      return;
    }
    if (!Foreground()) {
      Cancel();
      return;
    }
    released = true;
    option_started = false;
    capture->Release();
    Report("transcribing");
  }

  void Complete(std::string id, std::string transcript) {
    if (id != capture_id || !capture) {
      return;
    }
    if (!Foreground()) {
      Cancel();
      return;
    }
    if (!released || transcript.size() > kMaxTranscriptBytes ||
        !base::IsStringUTF8(transcript)) {
      transcript.clear();
    }
    capture.reset();
    option_started = false;
    Report("finished", base::TrimWhitespaceASCII(transcript, base::TRIM_ALL));
    capture_id.clear();
    released = false;
  }

  void Cancel() {
    if (!capture) {
      return;
    }
    capture->Cancel();
    capture.reset();
    option_started = false;
    released = false;
    Report("cancelled");
    capture_id.clear();
  }

  void Report(std::string_view phase, std::string_view transcript = {}) {
    if (target_id.empty()) {
      return;
    }
    auto event = base::DictValue()
                     .Set("targetId", target_id)
                     .Set("captureId", capture_id)
                     .Set("phase", phase);
    if (!transcript.empty()) {
      event.Set("transcript", transcript);
    }
    emit.Run(std::move(event));
  }

  bool EnablePreview(std::string target) {
    if (!Foreground()) {
      return false;
    }
    ResetPreview();
    catalog_job =
        helpers::SubmitHostSpeech(helpers::HostSpeechOperation::kStatus, "{}");
    if (!catalog_job) {
      return false;
    }
    preview_target = std::move(target);
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&WaitForSpeech, catalog_job),
        base::BindOnce(&State::OnVoiceCatalog, weak_factory.GetWeakPtr(),
                       catalog_job));
    return true;
  }

  void OnVoiceCatalog(scoped_refptr<helpers::HostSpeechJob> job,
                      std::optional<base::DictValue> reply) {
    if (job != catalog_job) {
      return;
    }
    catalog_job.reset();
    const auto* voices = reply ? reply->FindList("voices") : nullptr;
    if (!voices || !reply->FindBool("tts_available").value_or(false)) {
      emit.Run(base::DictValue()
                   .Set("targetId", preview_target)
                   .Set("phase", "unavailable"));
      return;
    }
    base::ListValue choices;
    for (const auto& candidate : *voices) {
      if (!candidate.is_string()) {
        continue;
      }
      const auto& id = candidate.GetString();
      if (id.empty() || id.size() > 200 || id.starts_with("--") ||
          std::ranges::find(voice_ids, id) != voice_ids.end()) {
        continue;
      }
      AVSpeechSynthesisVoice* voice = [AVSpeechSynthesisVoice
          voiceWithIdentifier:base::SysUTF8ToNSString(id)];
      if (voice.name.length == 0 ||
          ![voice.language.lowercaseString hasPrefix:@"en"]) {
        continue;
      }
      voice_ids.push_back(id);
      choices.Append(base::DictValue().Set("id", id).Set(
          "label", base::SysNSStringToUTF8(voice.name)));
      if (choices.size() == kMaxPreviewVoices) {
        break;
      }
    }
    emit.Run(base::DictValue()
                 .Set("targetId", preview_target)
                 .Set("phase", "voices")
                 .Set("voices", std::move(choices)));
  }

  bool PlayPreview(std::string_view target,
                   std::string id,
                   std::string_view text,
                   std::string_view voice_id) {
    if (preview_target != target || !Foreground() || capture ||
        (!voice_id.empty() &&
         std::ranges::find(voice_ids, voice_id) == voice_ids.end())) {
      return false;
    }
    StopPreview();
    auto body = base::WriteJson(
        base::DictValue().Set("text", text).Set("voice", voice_id));
    if (!body) {
      return false;
    }
    preview_job = helpers::SubmitHostSpeech(
        helpers::HostSpeechOperation::kSynthesize, *body);
    if (!preview_job) {
      return false;
    }
    preview_id = std::move(id);
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&WaitForSpeech, preview_job),
        base::BindOnce(&State::OnPreviewReady, weak_factory.GetWeakPtr(),
                       preview_job));
    return true;
  }

  void OnPreviewReady(scoped_refptr<helpers::HostSpeechJob> job,
                      std::optional<base::DictValue> reply) {
    if (job != preview_job) {
      return;
    }
    preview_job.reset();
    if (!Foreground() || capture) {
      StopPreview();
      return;
    }
    const auto* data = reply ? reply->FindString("audio_b64") : nullptr;
    const auto* type = reply ? reply->FindString("content_type") : nullptr;
    std::string wave;
    if (!data || !type || *type != "audio/wav" ||
        data->size() > kMaxPreviewEncodedBytes ||
        !base::Base64Decode(*data, &wave) || wave.empty()) {
      StopPreview("unavailable");
      return;
    }
    NSData* bytes = [NSData dataWithBytes:wave.data() length:wave.size()];
    player = [[AVAudioPlayer alloc] initWithData:bytes error:nullptr];
    if (!player || player.duration <= 0 || player.duration > 25.0 ||
        ![player play]) {
      StopPreview("unavailable");
      return;
    }
    ReportPreview("playing");
    playback_poll.Start(
        FROM_HERE, base::Milliseconds(50),
        base::BindRepeating(&State::CheckPlayback, weak_factory.GetWeakPtr()));
  }

  void CheckPlayback() {
    if (!Foreground()) {
      StopPreview();
    } else if (!player.isPlaying) {
      StopPreview("finished");
    }
  }

  void ReportPreview(std::string_view phase) {
    if (!preview_target.empty() && !preview_id.empty()) {
      emit.Run(base::DictValue()
                   .Set("targetId", preview_target)
                   .Set("requestId", preview_id)
                   .Set("phase", phase));
    }
  }

  void StopPreview(std::string_view phase = "stopped") {
    if (preview_job) {
      preview_job->Cancel();
      preview_job.reset();
    }
    playback_poll.Stop();
    [player stop];
    player = nil;
    ReportPreview(phase);
    preview_id.clear();
  }

  void ResetPreview() {
    preview_target.clear();
    StopPreview();
    voice_ids.clear();
    if (catalog_job) {
      catalog_job->Cancel();
      catalog_job.reset();
    }
  }

  void ResetCapture() {
    target_id.clear();
    CancelOption();
    Cancel();
  }

  void Interrupt() {
    StopPreview();
    CancelOption();
    Cancel();
  }

  void Reset() {
    ResetCapture();
    ResetPreview();
  }

  void PrimaryPageChanged(content::Page&) override { Reset(); }
  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus) override {
    Reset();
  }
  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility != content::Visibility::VISIBLE) {
      Interrupt();
    }
  }
  void OnWebContentsLostFocus(content::RenderWidgetHost*) override {
    Interrupt();
  }
  void WebContentsDestroyed() override { Reset(); }

  const Emit emit;
  id __strong monitor = nil;
  id __strong resign = nil;
  base::OneShotTimer hold;
  std::string target_id;
  std::string capture_id;
  scoped_refptr<helpers::DropSpeechCapture> capture;
  bool option_down = false;
  bool option_started = false;
  bool released = false;
  std::string preview_target;
  std::string preview_id;
  std::vector<std::string> voice_ids;
  scoped_refptr<helpers::HostSpeechJob> catalog_job;
  scoped_refptr<helpers::HostSpeechJob> preview_job;
  AVAudioPlayer* __strong player = nil;
  base::RepeatingTimer playback_poll;
  base::WeakPtrFactory<State> weak_factory{this};
};

WelcomeSpeech::WelcomeSpeech(content::WebContents* contents, Emit emit)
    : state_(std::make_unique<State>(contents, std::move(emit))) {}

WelcomeSpeech::~WelcomeSpeech() = default;

void WelcomeSpeech::Attach(std::string target_id) {
  if (state_->target_id != target_id) {
    state_->ResetCapture();
    state_->target_id = std::move(target_id);
  }
}

void WelcomeSpeech::Detach(std::string_view target_id) {
  if (state_->target_id == target_id) {
    state_->ResetCapture();
  }
}

bool WelcomeSpeech::Start(std::string_view target_id) {
  return state_->target_id == target_id && state_->Start();
}

void WelcomeSpeech::Release(std::string_view target_id,
                            std::string_view capture_id) {
  if (state_->target_id == target_id && state_->capture_id == capture_id) {
    state_->Release();
  }
}

void WelcomeSpeech::Cancel(std::string_view target_id,
                           std::string_view capture_id) {
  if (state_->target_id == target_id && state_->capture_id == capture_id) {
    state_->Cancel();
  }
}

bool WelcomeSpeech::EnablePreview(std::string target_id) {
  return state_->EnablePreview(std::move(target_id));
}

bool WelcomeSpeech::PlayPreview(std::string_view target_id,
                                std::string request_id,
                                std::string_view text,
                                std::string_view voice_id) {
  return state_->PlayPreview(target_id, std::move(request_id), text, voice_id);
}

void WelcomeSpeech::StopPreview(std::string_view target_id,
                                std::string_view request_id) {
  if (state_->preview_target == target_id && state_->preview_id == request_id) {
    state_->StopPreview();
  }
}

void WelcomeSpeech::DisablePreview(std::string_view target_id) {
  if (state_->preview_target == target_id) {
    state_->ResetPreview();
  }
}

}  // namespace magican::welcome
