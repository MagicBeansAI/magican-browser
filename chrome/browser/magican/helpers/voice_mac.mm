// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/voice_mac.h"

#import <Foundation/Foundation.h>
#include <dispatch/dispatch.h>
#include <stdint.h>

#include <algorithm>
#include <array>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

#include "base/apple/foundation_util.h"
#include "base/base64.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/memory/ref_counted.h"
#include "base/strings/string_util.h"
#include "base/strings/string_view_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/synchronization/lock.h"
#include "chrome/browser/magican/helpers/permission_preflight_mac.h"
#include "chrome/browser/magican/helpers/recording_test_gate.h"
#include "chrome/browser/magican/helpers/speech_audio_mac.h"

#if defined(MAGICAN_HELPER_HAS_VOICE)
#import <AppKit/AppKit.h>

#include "chrome/browser/magican/helpers/microphone_request_mac.h"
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

#if defined(MAGICAN_HELPER_HAS_VOICE)
enum class Duty { kWake, kPtt, kPlayback, kSpeech, kNote };

// The browser-side manager owns install/uninstall of the device-local wake
// model and passes its directory on arm. Accept only a complete, plain
// directory — absolute, no parent reference, not a link, with the acoustic
// model and config present — and keep the bundled model for anything else,
// so an arbitrary path can never aim the detector's file reads.
bool UsableManagedWakeModel(std::string_view directory) {
  if (directory.empty() || directory.size() > 1024 ||
      directory.find('\0') != std::string_view::npos) {
    return false;
  }
  const base::FilePath model{std::string(directory)};
  if (!model.IsAbsolute() || model.ReferencesParent() ||
      !base::DirectoryExists(model)) {
    return false;
  }
  for (base::FilePath parent = model; parent != parent.DirName();
       parent = parent.DirName()) {
    if (base::IsLink(parent)) {
      return false;
    }
  }
  const base::FilePath acoustic_model = model.Append("am").Append("final.mdl");
  const base::FilePath model_config = model.Append("conf").Append("model.conf");
  return !base::IsLink(acoustic_model) && !base::IsLink(model_config) &&
         base::PathExists(acoustic_model) && base::PathExists(model_config);
}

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
  if (name == "note") {
    return Duty::kNote;
  }
  return std::nullopt;
}

class SpeechJob : public base::RefCountedThreadSafe<SpeechJob> {
 public:
  void Run(NSString* command,
           NSURL* executable,
           NSString* file,
           const std::string& lease,
           const std::string& recording_id,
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
      if (file) {
        auto payload = base::DictValue().Set("lease", lease);
        if (!recording_id.empty()) {
          payload.Set("recording_id", recording_id);
        }
        if (transcribed) {
          payload.Set("transcript", std::move(transcript));
        } else {
          payload.Set("code", "speech_failed");
        }
        emit.Run({Message::Kind::kEvent, 0,
                  transcribed ? "voice.transcript" : "voice.error",
                  std::move(payload)});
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
  bool BeginRecording(std::string_view note = {},
                      std::string_view recording_id = {},
                      bool tagged_speech = false);
  base::FilePath SpeechRecordingPath(std::string_view recording_id) const;
  void RetireSpeechRecording();
  Message FinishRecordingTest(bool ready);
  Message CancelledRecordingTest();
  void RemoveNoteFile();
  std::optional<Message> ReadNoteChunk();
  void Clear();

  bool Submit(base::DictValue command) {
    auto encoded = base::WriteJson(command);
    return encoded && runtime_->Submit(base::as_byte_span(*encoded));
  }

  std::unique_ptr<os::SpeechAudio::VoiceRuntime> runtime_;
  VoiceEventCallback emit_;
  std::string lease_;
  std::optional<Duty> duty_;
  scoped_refptr<SpeechJob> speech_;
  scoped_refptr<SpeechJob> permission_job_;
  base::ScopedTempDir recording_dir_;
  base::File note_file_;
  std::string note_id_;
  base::FilePath note_path_;
  size_t note_offset_ = 0;
  size_t note_bytes_ = 0;
  bool recording_ = false;
  bool recording_ready_ = false;
  RecordingTestAttempt recording_attempt_;
  bool transcribe_pending_ = false;
  std::string speech_recording_id_;
  NSSound* __strong test_sound_ = nil;
};

void VoiceSessionMac::Clear() {
  if (speech_) {
    speech_->Cancel();
    speech_.reset();
  }
  runtime_.reset();
  RemoveNoteFile();
  speech_recording_id_.clear();
  if (recording_dir_.IsValid() && !recording_dir_.Delete()) {
    LOG(WARNING)
        << "Could not remove the helper's temporary recording directory";
  }
  recording_ = false;
  recording_ready_ = false;
  recording_attempt_.Settle();
  transcribe_pending_ = false;
  test_sound_ = nil;
}

bool VoiceSessionMac::StartSpeech(NSString* operation, NSString* file) {
  const auto path = HelperSpeechAudio().SpeechExecutable();
  NSURL* executable = path ? base::apple::FilePathToNSURL(*path) : nil;
  if (!executable ||
      ![NSFileManager.defaultManager isExecutableFileAtPath:executable.path] ||
      (speech_ && !speech_->Finished())) {
    return false;
  }
  speech_ = base::MakeRefCounted<SpeechJob>();
  const auto job = speech_;
  const auto report = emit_;
  const auto request_lease = lease_;
  const auto recording_id = file ? speech_recording_id_ : std::string();
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    job->Run(operation, executable, file, request_lease, recording_id, report);
  });
  return true;
}

Message VoiceSessionMac::FinishRecordingTest(bool ready) {
  const std::string test_id = recording_attempt_.id();
  recording_attempt_.Settle();
  recording_ = false;
  recording_ready_ = false;
  const auto path = recording_dir_.GetPath().Append("recording.wav");
  const int64_t bytes = ready ? base::GetFileSize(path).value_or(0) : 0;
  bool playback_ok = false;
  const char* playback_error = nullptr;
  if (!ready) {
    playback_error = "The recording test failed.";
  } else if (bytes <= 44) {
    playback_error = "The recording was empty.";
  } else {
    NSURL* url = base::apple::FilePathToNSURL(path);
    __block NSSound* sound = nil;
    __block BOOL started = NO;
    void (^play)(void) = ^{
      sound = [[NSSound alloc] initWithContentsOfURL:url byReference:NO];
      if (sound) {
        started = [sound play];
      }
    };
    if ([NSThread isMainThread]) {
      play();
    } else {
      dispatch_sync(dispatch_get_main_queue(), play);
    }
    if (started) {
      playback_ok = true;
      test_sound_ = sound;
    } else {
      playback_error = "The recording could not be played.";
    }
  }
  base::DeleteFile(path);
  int reported = 0;
  if (bytes > 0) {
    const auto limit = static_cast<int64_t>(std::numeric_limits<int>::max());
    reported = static_cast<int>(bytes > limit ? limit : bytes);
  }
  auto payload = base::DictValue()
                     .Set("lease", lease_)
                     .Set("test_id", test_id)
                     .Set("audio_bytes", reported)
                     .Set("playback_ok", playback_ok);
  if (playback_error) {
    payload.Set("playback_error", playback_error);
  }
  return {Message::Kind::kEvent, 0, "voice.recording.test", std::move(payload)};
}

Message VoiceSessionMac::CancelledRecordingTest() {
  const std::string test_id = recording_attempt_.id();
  recording_attempt_.Settle();
  recording_ = false;
  recording_ready_ = false;
  const auto path = recording_dir_.GetPath().Append("recording.wav");
  base::DeleteFile(path);
  return {Message::Kind::kEvent, 0, "voice.recording.test",
          base::DictValue()
              .Set("lease", lease_)
              .Set("test_id", test_id)
              .Set("cancelled", true)};
}

void VoiceSessionMac::RemoveNoteFile() {
  note_file_.Close();
  if (!note_path_.empty()) {
    base::DeleteFile(note_path_);
    note_path_.clear();
  }
  note_id_.clear();
}

base::FilePath VoiceSessionMac::SpeechRecordingPath(
    std::string_view recording_id) const {
  return recording_dir_.GetPath().Append(
      recording_id.empty() ? "recording.wav" : std::string(recording_id) + ".wav");
}

void VoiceSessionMac::RetireSpeechRecording() {
  if (!speech_recording_id_.empty()) {
    base::DeleteFile(
        SpeechRecordingPath(std::exchange(speech_recording_id_, {})));
  }
}

bool VoiceSessionMac::BeginRecording(std::string_view note,
                                     std::string_view recording_id,
                                     bool tagged_speech) {
  if (recording_ || note_file_.IsValid() || (speech_ && !speech_->Finished()) ||
      !HasMicrophoneGrant()) {
    return false;
  }
  if (!recording_dir_.IsValid() && !recording_dir_.CreateUniqueTempDir()) {
    return false;
  }
  const auto path = note.empty()
                        ? SpeechRecordingPath(tagged_speech ? recording_id : "")
                        : recording_dir_.GetPath().Append(std::string(note) +
                                                         ".wav");
  // Create with owner-only access. The recording runtime truncates this
  // fixed file inside the private directory.
  {
    base::File file(path,
                    base::File::FLAG_CREATE_ALWAYS | base::File::FLAG_WRITE);
    if (!file.IsValid()) {
      return false;
    }
  }
  auto command =
      base::DictValue().Set("method", "record").Set("wav_path", path.value());
  const std::string_view id = recording_id.empty() ? note : recording_id;
  if (!id.empty()) {
    command.Set("recording_id", id);
  }
  if (!note.empty()) {
    note_path_ = path;
  }
  if (!Submit(std::move(command))) {
    RemoveNoteFile();
    if (tagged_speech) {
      base::DeleteFile(path);
    }
    return false;
  }
  recording_ = true;
  recording_ready_ = false;
  return true;
}

std::optional<Message> VoiceSessionMac::ReadNoteChunk() {
  if (!note_file_.IsValid()) {
    return std::nullopt;
  }
  std::array<uint8_t, kVoiceNoteChunkBytes> storage;
  const size_t size = std::min(storage.size(), note_bytes_ - note_offset_);
  const auto bytes = base::span(storage).first(size);
  if (!note_file_.ReadAndCheck(note_offset_, bytes)) {
    RemoveNoteFile();
    return Message{Message::Kind::kEvent, 0, "voice.error",
                   base::DictValue()
                       .Set("lease", lease_)
                       .Set("code", "recording_unavailable")};
  }
  auto payload = base::DictValue()
                     .Set("lease", lease_)
                     .Set("note_id", note_id_)
                     .Set("offset", static_cast<int>(note_offset_))
                     .Set("wav", base::Base64Encode(bytes))
                     .Set("done", note_offset_ + size == note_bytes_);
  note_offset_ += size;
  if (note_offset_ == note_bytes_) {
    RemoveNoteFile();
  }
  return Message{Message::Kind::kEvent, 0, "voice.note.chunk",
                 std::move(payload)};
}

Message VoiceSessionMac::Handle(const Message& request) {
  if (request.name == "helper.permissions" && request.payload.empty()) {
    const auto path = HelperSpeechAudio().SpeechExecutable();
    NSURL* executable = path ? base::apple::FilePathToNSURL(*path) : nil;
    if (executable &&
        [NSFileManager.defaultManager isExecutableFileAtPath:executable.path] &&
        (!permission_job_ || permission_job_->Finished()) &&
        (!speech_ || speech_->Finished())) {
      permission_job_ = base::MakeRefCounted<SpeechJob>();
      const auto job = permission_job_;
      const auto report = emit_;
      dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        job->Run(@"status", executable, nil, std::string(), std::string(),
                 report);
      });
    }
    return Result(request, ReadNativePermissionStatus());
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
    auto runtime = HelperSpeechAudio().CreateVoiceRuntime();
    if (!runtime.has_value()) {
      return Error(request, "voice_unavailable");
    }
    runtime_ = std::move(*runtime);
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
    return Result(
        request,
        base::DictValue().Set(
            "microphone",
            PermissionWord(HelperPermissions()
                               .Read(os::PermissionKind::kMicrophone)
                               .value_or(os::PermissionGrant::kUnknown))));
  }
  if (name == "voice.mic.authorize" && params.size() == 1 &&
      (*duty_ != Duty::kPlayback)) {
    const auto report = emit_;
    const auto request_lease = lease_;
    HelperPermissionRequests().Request(
        os::PermissionKind::kMicrophone,
        base::BindOnce(^(os::OsResult<os::PermissionGrant> status) {
          report.Run({Message::Kind::kEvent, 0, "voice.permission",
                      base::DictValue()
                          .Set("lease", request_lease)
                          .Set("target", "microphone")
                          .Set("status", PermissionWord(status.value_or(
                                             os::PermissionGrant::kMissing)))});
        }));
    return Result(request);
  }
  if (*duty_ == Duty::kSpeech) {
    const auto* recording_id = params.FindString("recording_id");
    if (params.size() == 1 &&
        (name == "voice.speech.status" || name == "voice.speech.authorize")) {
      NSString* operation =
          name == "voice.speech.status" ? @"status" : @"authorize";
      return StartSpeech(operation, nil) ? Result(request)
                                         : Error(request, "speech_unavailable");
    }
    if (name == "voice.speech.cancel" && params.size() == 1) {
      RetireSpeechRecording();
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
    if (name == "voice.speech.record" || name == "voice.speech.transcribe") {
      if (params.size() != 1 &&
          (params.size() != 2 || !recording_id || !ValidLease(*recording_id))) {
        return Error(request, "invalid_recording_id");
      }
      const std::string_view id = recording_id ? *recording_id : "";
      if (name == "voice.speech.record") {
        if ((!id.empty() && id == speech_recording_id_) ||
            !BeginRecording({}, id, /*tagged_speech=*/!id.empty())) {
          return Error(request, "recording_unavailable");
        }
        RetireSpeechRecording();
        speech_recording_id_ = id;
        return Result(request);
      }
      if (id != speech_recording_id_) {
        return Error(request, "recording_id_mismatch");
      }
      if (recording_ready_) {
        const auto path = SpeechRecordingPath(id);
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

  if (*duty_ == Duty::kNote && params.size() == 2 &&
      base::StartsWith(name, "voice.note.")) {
    const auto* note = params.FindString("note_id");
    if (!note || !ValidLease(*note)) {
      return Error(request, "invalid_note_id");
    }
    if (name == "voice.note.start" && note_id_.empty() &&
        BeginRecording(*note)) {
      note_id_ = *note;
      return Result(request);
    }
    if (note_id_ != *note) {
      return Error(request, "note_lease_refused");
    }
    if (name == "voice.note.finish" && recording_ &&
        Submit(base::DictValue().Set("method", "stop_recording"))) {
      return Result(request);
    }
    if (name == "voice.note.cancel" &&
        Submit(base::DictValue().Set("method", "cancel"))) {
      recording_ = false;
      RemoveNoteFile();
      return Result(request);
    }
    return Error(request, "recording_unavailable");
  }

  base::DictValue command;
  if (name == "voice.gesture" && (params.size() == 2 || params.size() == 3) &&
      (*duty_ == Duty::kPtt || *duty_ == Duty::kWake)) {
    const std::string* gesture = params.FindString("gesture");
    if (!gesture) {
      return Error(request, "invalid_voice_gesture");
    }
    if (*gesture == "hold_start") {
      if (!HasMicrophoneGrant()) {
        return Error(request, "microphone_not_granted");
      }
      command.Set("method", "engage");
      command.Set("half_duplex", params.FindBool("half_duplex").value_or(true));
    } else if (*gesture == "hold_release") {
      command.Set("method", "release");
    } else if (*gesture == "cancel") {
      command.Set("method", "cancel");
    }
  } else if (name == "voice.wake.arm" && params.size() >= 2 &&
             params.size() <= 3 && *duty_ == Duty::kWake) {
    const std::string* phrase = params.FindString("phrase");
    if (!phrase || phrase->empty() || phrase->size() > 128) {
      return Error(request, "invalid_wake_phrase");
    }
    if (!HasMicrophoneGrant()) {
      return Error(request, "microphone_not_granted");
    }
    std::string model_dir;
    if (const std::string* managed = params.FindString("model_dir")) {
      if (UsableManagedWakeModel(*managed)) {
        model_dir = *managed;
      }
    }
    if (model_dir.empty()) {
      NSURL* model = [NSBundle.mainBundle.resourceURL
          URLByAppendingPathComponent:@"vosk-model"
                          isDirectory:YES];
      model_dir = base::SysNSStringToUTF8(model.path);
    }
    command.Set("method", "arm_wake");
    command.Set("phrase", *phrase);
    command.Set("model_dir", model_dir);
  } else if (name == "voice.wake.disarm" && params.size() == 1 &&
             *duty_ == Duty::kWake) {
    command.Set("method", "disarm_wake");
  } else if (name == "voice.ptt.engage" && params.size() == 2 &&
             *duty_ == Duty::kPtt) {
    auto half_duplex = params.FindBool("half_duplex");
    if (!half_duplex || !HasMicrophoneGrant()) {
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

  if (name == "voice.recording.test" && params.size() == 2 &&
      *duty_ != Duty::kPlayback) {
    const std::string* test_id = params.FindString("test_id");
    if (!test_id || !ValidLease(*test_id)) {
      return Error(request, "invalid_recording_test");
    }
    if (recording_ || recording_attempt_.open() || !note_id_.empty() ||
        (speech_ && !speech_->Finished())) {
      return Error(request, "voice_busy");
    }
    if (!BeginRecording({}, *test_id)) {
      return Error(request, "recording_unavailable");
    }
    recording_attempt_.Begin(*test_id);
    return Result(request);
  }
  if ((name == "voice.recording.test.stop" ||
       name == "voice.recording.test.abort") &&
      params.size() == 2 && recording_attempt_.open()) {
    const std::string* test_id = params.FindString("test_id");
    if (!test_id || !ValidLease(*test_id) ||
        *test_id != recording_attempt_.id()) {
      return Error(request, "recording_test_mismatch");
    }
    const bool stop = name == "voice.recording.test.stop";
    if (stop && recording_ &&
        Submit(base::DictValue().Set("method", "stop_recording"))) {
      return Result(request);
    }
    // The first cancel only enqueues. A repeat means that event never
    // arrived, so retire the runtime before another test can consume it.
    // This is not a normal settle: the lease's runtime is gone, and the
    // browser must acquire again before the next command.
    if (recording_attempt_.cancel_queued()) {
      Clear();
      return Error(request, "recording_runtime_retired");
    }
    if (recording_ &&
        !Submit(base::DictValue()
                    .Set("method", "cancel")
                    .Set("recording_id", recording_attempt_.id()))) {
      Clear();
      return Error(request, "voice_unavailable");
    }
    if (!recording_) {
      recording_attempt_.Settle();
      return Error(request, "recording_test_settled");
    }
    recording_attempt_.NoteCancel();
    return Result(request);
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
  if (auto note = ReadNoteChunk()) {
    return note;
  }
  std::array<uint8_t, 32 * 1024> data;
  const size_t size = runtime_->TakeEvent(data);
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
  if (recording_attempt_.open() &&
      (*name == "voice.recording.ready" || *name == "voice.error")) {
    const auto disposition =
        recording_attempt_.Observe(*name, params->FindString("recording_id"));
    // A different recording id belongs to an older test. Drop it instead
    // of stamping the current test id onto that event.
    if (disposition == RecordingTestEvent::kUnrelated) {
      return std::nullopt;
    }
    if (disposition == RecordingTestEvent::kCancelled) {
      return CancelledRecordingTest();
    }
    return FinishRecordingTest(disposition == RecordingTestEvent::kReady);
  }
  if (*name == "voice.recording.ready" && *duty_ == Duty::kNote) {
    const auto* recorded = params->FindString("recording_id");
    if (!recorded || note_id_.empty() || *recorded != note_id_) {
      return std::nullopt;
    }
    recording_ = false;
    note_file_ =
        base::File(note_path_, base::File::FLAG_OPEN | base::File::FLAG_READ);
    const int64_t note_length = note_file_.GetLength();
    if (note_length <= 44 ||
        note_length > static_cast<int64_t>(kMaxVoiceNoteBytes)) {
      RemoveNoteFile();
      return Message{Message::Kind::kEvent, 0, "voice.error",
                     base::DictValue()
                         .Set("lease", lease_)
                         .Set("code", "recording_size_invalid")};
    }
    note_offset_ = 0;
    note_bytes_ = note_length;
    return ReadNoteChunk();
  }
  if (*duty_ == Duty::kSpeech &&
      (*name == "voice.recording.ready" || *name == "voice.error")) {
    const auto* id = params->FindString("recording_id");
    if (id ? *id != speech_recording_id_ : !speech_recording_id_.empty()) {
      return std::nullopt;
    }
  }
  if (*name == "voice.recording.ready" && *duty_ == Duty::kSpeech) {
    recording_ = false;
    recording_ready_ = true;
    if (std::exchange(transcribe_pending_, false)) {
      const auto path = SpeechRecordingPath(speech_recording_id_);
      if (!StartSpeech(@"transcribe", base::SysUTF8ToNSString(path.value()))) {
        return Message{Message::Kind::kEvent, 0, "voice.error",
                       base::DictValue()
                           .Set("lease", lease_)
                           .Set("recording_id", speech_recording_id_)
                           .Set("code", "speech_unavailable")};
      }
    }
  } else if (*name == "voice.error" && *duty_ == Duty::kNote) {
    recording_ = false;
    RemoveNoteFile();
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
      return Result(request, ReadNativePermissionStatus());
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
