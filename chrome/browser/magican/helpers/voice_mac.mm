// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/voice_mac.h"

#import <AVFoundation/AVFoundation.h>
#import <ApplicationServices/ApplicationServices.h>
#include <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#include <dispatch/dispatch.h>
#include <stdint.h>

#include <array>
#include <string>
#include <string_view>
#include <utility>

#include "base/apple/foundation_util.h"
#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/files/scoped_temp_dir.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/memory/ref_counted.h"
#include "base/strings/string_util.h"
#include "base/strings/string_view_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/synchronization/lock.h"

#if defined(MAGICAN_HELPER_HAS_VOICE)
extern "C" {
struct VoiceRuntime;
VoiceRuntime* magican_voice_create();
int magican_voice_submit(VoiceRuntime*, const uint8_t*, size_t);
size_t magican_voice_take_event(VoiceRuntime*, uint8_t*, size_t);
void magican_voice_destroy(VoiceRuntime*);
}
#endif

namespace magican::helpers {
namespace {

Message Error(const Message& request, const char* code) {
  return {Message::Kind::kError,
          request.id,
          {},
          base::DictValue().Set("code", code)};
}

Message Result(const Message& request, base::DictValue result = {}) {
  return {Message::Kind::kResult, request.id, {}, std::move(result)};
}

AVAuthorizationStatus MicrophoneStatus() {
  return [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
}

const char* StatusWord(AVAuthorizationStatus status) {
  switch (status) {
    case AVAuthorizationStatusAuthorized:
      return "granted";
    case AVAuthorizationStatusNotDetermined:
      return "unknown";
    case AVAuthorizationStatusRestricted:
    case AVAuthorizationStatusDenied:
      return "missing";
  }
  return "unknown";
}

base::DictValue ReadPermissionStatus() {
  return base::DictValue()
      .Set("microphone", StatusWord(MicrophoneStatus()))
      .Set("accessibility", AXIsProcessTrusted() ? "granted" : "missing")
      .Set("screen_recording",
           CGPreflightScreenCaptureAccess() ? "granted" : "missing");
}

#if defined(MAGICAN_HELPER_HAS_VOICE)
enum class Duty { kWake, kPtt, kPlayback, kSpeech };

bool ValidLease(std::string_view lease) {
  return !lease.empty() && lease.size() <= 64 &&
         base::ContainsOnlyChars(lease, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKL"
                                        "MNOPQRSTUVWXYZ0123456789-_");
}

std::optional<Duty> ParseDuty(std::string_view name) {
  if (name == "wake") {
    return Duty::kWake;
  }
  if (name == "ptt") {
    return Duty::kPtt;
  }
  if (name == "playback") {
    return Duty::kPlayback;
  }
  if (name == "speech") {
    return Duty::kSpeech;
  }
  return std::nullopt;
}

NSURL* SpeechExecutable() {
  return [NSBundle.mainBundle.executableURL.URLByDeletingLastPathComponent
      URLByAppendingPathComponent:@"magician-macos-speech-helper.bin"];
}

class SpeechJob : public base::RefCountedThreadSafe<SpeechJob> {
 public:
  void Run(NSString* command,
           NSURL* executable,
           NSString* file,
           const std::string& lease,
           const VoiceEventCallback& emit) {
    @autoreleasepool {
      NSPipe* output = [NSPipe pipe];
      NSTask* task = [[NSTask alloc] init];
      task.executableURL = executable;
      task.arguments = file ? @[ command, @"--file", file ] : @[ command ];
      task.standardOutput = output;
      task.standardError = NSFileHandle.fileHandleWithNullDevice;
      {
        base::AutoLock lock(lock_);
        if (cancelled_) {
          return;
        }
        if (![task launchAndReturnError:nil]) {
          task = nil;
        }
        task_ = task;
      }

      std::string status = "unknown";
      std::string transcript;
      bool transcribed = false;
      if (task) {
        constexpr NSUInteger kOutputLimit = 32 * 1024;
        NSData* data =
            [output.fileHandleForReading readDataOfLength:kOutputLimit];
        if (data.length == kOutputLimit) {
          // Stop a child that tried to exceed the fixed reply capacity.
          [output.fileHandleForReading closeFile];
          if (task.isRunning) {
            [task terminate];
          }
        }
        [task waitUntilExit];
        if (task.terminationStatus == 0 && data.length != 0 &&
            data.length < kOutputLimit) {
          auto value = base::JSONReader::ReadDict(
              base::as_string_view(base::apple::NSDataToSpan(data)),
              base::JSON_PARSE_RFC);
          if (value && file) {
            const auto* text = value->FindString("transcript");
            if (text && text->size() <= 8 * 1024) {
              transcript = *text;
              transcribed = true;
            }
          } else if (value) {
            const auto* word = value->FindString("status");
            if (value->FindBool("authorized").value_or(false)) {
              status = "granted";
            } else if (word && (*word == "denied" || *word == "restricted")) {
              status = "missing";
            }
          }
        }
      }
      base::AutoLock lock(lock_);
      finished_ = true;
      task_ = nil;
      if (cancelled_) {
        return;
      }
      if (lease.empty()) {
        emit.Run({Message::Kind::kEvent, 0, "helper.permissions",
                  base::DictValue().Set("speech_recognition", status)});
        return;
      }
      if (file && transcribed) {
        emit.Run({Message::Kind::kEvent, 0, "voice.transcript",
                  base::DictValue()
                      .Set("lease", lease)
                      .Set("transcript", transcript)});
      } else if (file) {
        emit.Run({Message::Kind::kEvent, 0, "voice.error",
                  base::DictValue()
                      .Set("lease", lease)
                      .Set("code", "speech_failed")});
      } else {
        emit.Run({Message::Kind::kEvent, 0, "voice.permission",
                  base::DictValue()
                      .Set("lease", lease)
                      .Set("target", "speech")
                      .Set("status", status)});
      }
    }
  }

  void Cancel() {
    base::AutoLock lock(lock_);
    cancelled_ = true;
    if (task_.isRunning) {
      [task_ terminate];
    }
  }

  bool Finished() {
    base::AutoLock lock(lock_);
    return finished_;
  }

 private:
  friend class base::RefCountedThreadSafe<SpeechJob>;
  ~SpeechJob() = default;

  base::Lock lock_;
  NSTask* __strong task_ GUARDED_BY(lock_) = nil;
  bool cancelled_ GUARDED_BY(lock_) = false;
  bool finished_ GUARDED_BY(lock_) = false;
};

using Runtime = std::unique_ptr<VoiceRuntime, decltype(&magican_voice_destroy)>;

class VoiceSessionMac final : public VoiceSession {
 public:
  explicit VoiceSessionMac(VoiceEventCallback emit) : emit_(std::move(emit)) {}

  ~VoiceSessionMac() override {
    if (permission_job_) {
      permission_job_->Cancel();
    }
    Clear();
  }

  Message Handle(const Message& request) override;
  std::optional<Message> TakeEvent() override;
  bool active() const override { return runtime_ != nullptr; }

 private:
  bool StartSpeech(NSString* operation, NSString* file);
  void Clear();

  bool Submit(base::DictValue command) {
    auto encoded = base::WriteJson(command);
    return encoded && magican_voice_submit(
                          runtime_.get(),
                          reinterpret_cast<const uint8_t*>(encoded->data()),
                          encoded->size()) == 0;
  }

  Runtime runtime_{nullptr, &magican_voice_destroy};
  VoiceEventCallback emit_;
  std::string lease_;
  std::optional<Duty> duty_;
  scoped_refptr<SpeechJob> speech_;
  scoped_refptr<SpeechJob> permission_job_;
  base::ScopedTempDir recording_dir_;
  bool recording_ = false;
  bool recording_ready_ = false;
  bool transcribe_pending_ = false;
};

void VoiceSessionMac::Clear() {
  if (speech_) {
    speech_->Cancel();
    speech_.reset();
  }
  runtime_.reset();
  if (recording_dir_.IsValid() && !recording_dir_.Delete()) {
    LOG(WARNING)
        << "Could not remove the helper's temporary recording directory";
  }
  recording_ = false;
  recording_ready_ = false;
  transcribe_pending_ = false;
}

bool VoiceSessionMac::StartSpeech(NSString* operation, NSString* file) {
  NSURL* executable = SpeechExecutable();
  if (!executable ||
      ![NSFileManager.defaultManager isExecutableFileAtPath:executable.path] ||
      (speech_ && !speech_->Finished())) {
    return false;
  }
  speech_ = base::MakeRefCounted<SpeechJob>();
  const auto job = speech_;
  const auto report = emit_;
  const auto request_lease = lease_;
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    job->Run(operation, executable, file, request_lease, report);
  });
  return true;
}

Message VoiceSessionMac::Handle(const Message& request) {
  if (request.name == "helper.permissions" && request.payload.empty()) {
    NSURL* executable = SpeechExecutable();
    if (executable &&
        [NSFileManager.defaultManager isExecutableFileAtPath:executable.path] &&
        (!permission_job_ || permission_job_->Finished()) &&
        (!speech_ || speech_->Finished())) {
      permission_job_ = base::MakeRefCounted<SpeechJob>();
      const auto job = permission_job_;
      const auto report = emit_;
      dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        job->Run(@"status", executable, nil, std::string(), report);
      });
    }
    return Result(request, ReadPermissionStatus());
  }
  const auto& params = request.payload;
  const std::string* lease = params.FindString("lease");
  if (!lease || !ValidLease(*lease)) {
    return Error(request, "invalid_voice_lease");
  }
  const auto& name = request.name;

  if (name == "voice.acquire") {
    const std::string* requested = params.FindString("duty");
    auto duty = requested ? ParseDuty(*requested) : std::nullopt;
    if (params.size() != 2 || !duty) {
      return Error(request, "invalid_voice_duty");
    }
    if (active()) {
      return Error(request, "voice_owned");
    }
    runtime_.reset(magican_voice_create());
    if (!runtime_) {
      return Error(request, "voice_unavailable");
    }
    duty_ = duty;
    lease_ = *lease;
    return Result(request);
  }
  if (!active() || lease_ != *lease) {
    return Error(request, "voice_lease_refused");
  }
  if (name == "voice.release" && params.size() == 1) {
    Clear();
    lease_.clear();
    duty_.reset();
    return Result(request);
  }
  if (name == "voice.mic.status" && params.size() == 1 &&
      (*duty_ != Duty::kPlayback)) {
    return Result(request, base::DictValue().Set(
                               "microphone", StatusWord(MicrophoneStatus())));
  }
  if (name == "voice.mic.authorize" && params.size() == 1 &&
      (*duty_ != Duty::kPlayback)) {
    const auto report = emit_;
    const auto request_lease = lease_;
    [AVCaptureDevice
        requestAccessForMediaType:AVMediaTypeAudio
                completionHandler:^(BOOL granted) {
                  report.Run(
                      {Message::Kind::kEvent, 0, "voice.permission",
                       base::DictValue()
                           .Set("lease", request_lease)
                           .Set("target", "microphone")
                           .Set("status", granted ? "granted" : "missing")});
                }];
    return Result(request);
  }
  if (*duty_ == Duty::kSpeech && params.size() == 1) {
    if (name == "voice.speech.status" || name == "voice.speech.authorize") {
      NSString* operation =
          name == "voice.speech.status" ? @"status" : @"authorize";
      return StartSpeech(operation, nil) ? Result(request)
                                         : Error(request, "speech_unavailable");
    }
    if (name == "voice.speech.record") {
      if (recording_ || (speech_ && !speech_->Finished())) {
        return Error(request, "speech_busy");
      }
      if (MicrophoneStatus() != AVAuthorizationStatusAuthorized) {
        return Error(request, "microphone_not_granted");
      }
      if (!recording_dir_.IsValid() && !recording_dir_.CreateUniqueTempDir()) {
        return Error(request, "recording_unavailable");
      }
      if (!Submit(base::DictValue()
                      .Set("method", "record")
                      .Set("wav_path", recording_dir_.GetPath()
                                           .Append("recording.wav")
                                           .value()))) {
        return Error(request, "voice_busy");
      }
      recording_ = true;
      recording_ready_ = false;
      return Result(request);
    }
    if (name == "voice.speech.cancel") {
      if (!Submit(base::DictValue().Set("method", "cancel"))) {
        return Error(request, "voice_busy");
      }
      if (speech_) {
        speech_->Cancel();
        speech_.reset();
      }
      recording_ = false;
      recording_ready_ = false;
      transcribe_pending_ = false;
      return Result(request);
    }
    if (name == "voice.speech.transcribe") {
      if (recording_ready_) {
        const auto path = recording_dir_.GetPath().Append("recording.wav");
        return StartSpeech(@"transcribe", base::SysUTF8ToNSString(path.value()))
                   ? Result(request)
                   : Error(request, "speech_unavailable");
      }
      if (!recording_ || transcribe_pending_ ||
          !Submit(base::DictValue().Set("method", "stop_recording"))) {
        return Error(request, "recording_unavailable");
      }
      transcribe_pending_ = true;
      return Result(request);
    }
  }

  base::DictValue command;
  if (name == "voice.gesture" && params.size() == 2 &&
      (*duty_ == Duty::kPtt || *duty_ == Duty::kWake)) {
    const std::string* gesture = params.FindString("gesture");
    if (!gesture) {
      return Error(request, "invalid_voice_gesture");
    }
    if (*gesture == "hold_start") {
      if (MicrophoneStatus() != AVAuthorizationStatusAuthorized) {
        return Error(request, "microphone_not_granted");
      }
      command.Set("method", "engage");
      command.Set("half_duplex", true);
    } else if (*gesture == "hold_release") {
      command.Set("method", "release");
    } else if (*gesture == "cancel") {
      command.Set("method", "cancel");
    }
  } else if (name == "voice.wake.arm" && params.size() == 2 &&
             *duty_ == Duty::kWake) {
    const std::string* phrase = params.FindString("phrase");
    if (!phrase || phrase->empty() || phrase->size() > 128) {
      return Error(request, "invalid_wake_phrase");
    }
    if (MicrophoneStatus() != AVAuthorizationStatusAuthorized) {
      return Error(request, "microphone_not_granted");
    }
    NSURL* model = [NSBundle.mainBundle.resourceURL
        URLByAppendingPathComponent:@"vosk-model"
                        isDirectory:YES];
    command.Set("method", "arm_wake");
    command.Set("phrase", *phrase);
    command.Set("model_dir", base::SysNSStringToUTF8(model.path));
  } else if (name == "voice.wake.disarm" && params.size() == 1 &&
             *duty_ == Duty::kWake) {
    command.Set("method", "disarm_wake");
  } else if (name == "voice.ptt.engage" && params.size() == 2 &&
             *duty_ == Duty::kPtt) {
    auto half_duplex = params.FindBool("half_duplex");
    if (!half_duplex || MicrophoneStatus() != AVAuthorizationStatusAuthorized) {
      return Error(request, "microphone_not_granted");
    }
    command.Set("method", "engage");
    command.Set("half_duplex", *half_duplex);
  } else if (name == "voice.ptt.release" && params.size() == 1 &&
             *duty_ == Duty::kPtt) {
    command.Set("method", "release");
  } else if ((*duty_ == Duty::kPtt || *duty_ == Duty::kPlayback ||
              *duty_ == Duty::kWake) &&
             base::StartsWith(name, "voice.output.")) {
    if (name == "voice.output.audio" && params.size() == 2) {
      const std::string* pcm = params.FindString("pcm");
      if (!pcm || pcm->empty() || pcm->size() > 28'000) {
        return Error(request, "invalid_voice_audio");
      }
      command.Set("method", "output_audio");
      command.Set("pcm", *pcm);
    } else if (params.size() == 1 && name == "voice.output.start") {
      command.Set("method", "start_output");
    } else if (params.size() == 1 && name == "voice.output.begin") {
      command.Set("method", "output_begin");
    } else if (params.size() == 1 && name == "voice.output.end") {
      command.Set("method", "output_end");
    } else if (params.size() == 1 && name == "voice.output.clear") {
      command.Set("method", "clear_output");
    }
  }

  if (command.empty()) {
    return Error(request, "unsupported_voice_command");
  }
  return Submit(std::move(command)) ? Result(request)
                                    : Error(request, "voice_busy");
}

std::optional<Message> VoiceSessionMac::TakeEvent() {
  if (!active()) {
    return std::nullopt;
  }
  std::array<uint8_t, 32 * 1024> data;
  const size_t size =
      magican_voice_take_event(runtime_.get(), data.data(), data.size());
  if (!size || size > data.size()) {
    return std::nullopt;
  }
  auto event = base::JSONReader::ReadDict(
      base::as_string_view(base::span(data).first(size)), base::JSON_PARSE_RFC);
  if (!event) {
    return std::nullopt;
  }
  const std::string* name = event->FindString("event");
  auto* params = event->FindDict("params");
  if (!name || !params ||
      (*name != "voice.state" && *name != "voice.error" &&
       *name != "voice.wake" && *name != "voice.audio" &&
       *name != "voice.recording.ready")) {
    return std::nullopt;
  }
  if (*name == "voice.recording.ready" && *duty_ == Duty::kSpeech) {
    recording_ = false;
    recording_ready_ = true;
    if (std::exchange(transcribe_pending_, false)) {
      const auto path = recording_dir_.GetPath().Append("recording.wav");
      if (!StartSpeech(@"transcribe", base::SysUTF8ToNSString(path.value()))) {
        return Message{Message::Kind::kEvent, 0, "voice.error",
                       base::DictValue()
                           .Set("lease", lease_)
                           .Set("code", "speech_unavailable")};
      }
    }
  } else if (*name == "voice.error" && *duty_ == Duty::kSpeech) {
    recording_ = false;
    recording_ready_ = false;
    transcribe_pending_ = false;
  }
  params->Set("lease", lease_);
  return Message{Message::Kind::kEvent, 0, *name, std::move(*params)};
}
#else
class UnavailableVoiceSession final : public VoiceSession {
 public:
  Message Handle(const Message& request) override {
    if (request.name == "helper.permissions" && request.payload.empty()) {
      return Result(request, ReadPermissionStatus());
    }
    return Error(request, "voice_bundle_unavailable");
  }
  std::optional<Message> TakeEvent() override { return std::nullopt; }
  bool active() const override { return false; }
};
#endif

}  // namespace

std::unique_ptr<VoiceSession> VoiceSession::Create(VoiceEventCallback emit) {
#if defined(MAGICAN_HELPER_HAS_VOICE)
  return std::make_unique<VoiceSessionMac>(std::move(emit));
#else
  return std::make_unique<UnavailableVoiceSession>();
#endif
}

}  // namespace magican::helpers
