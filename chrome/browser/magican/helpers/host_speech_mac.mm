// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/host_speech_mac.h"

#include <dispatch/dispatch.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string>
#include <utility>

#include "base/apple/foundation_util.h"
#include "base/base64.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/magican/helpers/speech_audio_mac.h"
#include "chrome/browser/magican/host/host_route_process.h"

namespace magican::helpers {
namespace {

constexpr size_t kMaxWaveBytes = 47 * 1024 * 1024;

struct Reply {
  int status = 200;
  base::DictValue body;
};

Reply Error(const char* reason) {
  return {500, base::DictValue().Set("ok", false).Set("error", reason)};
}

std::string Trim(std::string_view value) {
  const auto utf16 = base::UTF8ToUTF16(value);
  return base::UTF16ToUTF8(base::TrimWhitespace(utf16, base::TRIM_ALL));
}

bool IsOptionValue(std::string_view value) {
  return !value.starts_with("--") && value.find('\0') == std::string_view::npos;
}

bool StringsOrNull(const base::DictValue& body,
                   std::initializer_list<const char*> keys) {
  return std::ranges::all_of(keys, [&](const char* key) {
    const auto* value = body.Find(key);
    return !value || value->is_none() || value->is_string();
  });
}

std::string Text(const base::DictValue& body, std::string_view key) {
  const auto* value = body.FindString(key);
  return value ? Trim(*value) : std::string();
}

const char* AudioExt(const base::DictValue& body) {
  const auto filename = base::ToLowerASCII(Text(body, "filename"));
  const auto mime = base::ToLowerASCII(Text(body, "content_type"));
  if (filename.ends_with(".wav")) {
    return "wav";
  }
  if (filename.ends_with(".m4a") || filename.ends_with(".mp4")) {
    return "m4a";
  }
  if (filename.ends_with(".aiff") || filename.ends_with(".aif")) {
    return "aiff";
  }
  if (mime.find("wav") != std::string::npos) {
    return "wav";
  }
  if (mime.find("mp4") != std::string::npos ||
      mime.find("m4a") != std::string::npos) {
    return "m4a";
  }
  return mime.find("aif") != std::string::npos ? "aiff" : "audio";
}

std::optional<base::DictValue> RunSwift(base::CommandLine& command,
                                        base::TimeDelta timeout,
                                        int wake) {
  command.AppendArg("--parent-pid");
  command.AppendArg(base::NumberToString(getpid()));
  auto result = host::RunHostCommand(command, timeout, wake);
  if (!result || result->exit_code != 0) {
    return std::nullopt;
  }
  return base::JSONReader::ReadDict(result->stdout_text, base::JSON_PARSE_RFC);
}

Reply SpeechStatus(const base::FilePath& executable, bool exists, int wake) {
  base::DictValue body;
  body.Set("available", exists);
  body.Set("stt_available", false);
  body.Set("tts_available", exists);
  body.Set("helper_path", executable.value());
  body.Set("helper_exists", exists);
  body.Set("stt_authorized", base::Value());
  body.Set("stt_authorization_status", base::Value());
  body.Set("reason", base::Value());
  body.Set("voices", base::ListValue());
  if (!exists) {
    body.Set("reason", "macOS Speech helper not found");
    return {200, std::move(body)};
  }

  base::CommandLine command(executable);
  command.AppendArg("status");
  auto status = RunSwift(command, base::Seconds(5), wake);
  const auto authorized =
      status ? status->FindBool("authorized") : std::nullopt;
  const auto* word = status ? status->FindString("status") : nullptr;
  if (!word || !authorized.has_value()) {
    return {503, base::DictValue()
                     .Set("ready", false)
                     .Set("transient", true)
                     .Set("reason", "macOS Speech helper status failed")};
  }
  body.Set("stt_available", *authorized);
  body.Set("stt_authorized", *authorized);
  body.Set("stt_authorization_status", *word);
  if (!*authorized) {
    body.Set("reason", "macOS Speech recognition authorization is " + *word);
  }
  if (const auto* voices = status ? status->FindList("voices") : nullptr) {
    body.Set("voices", voices->Clone());
  }
  return {200, std::move(body)};
}

bool WritePrivateFile(const base::FilePath& path, std::string_view bytes) {
  base::File file(path, base::File::FLAG_CREATE | base::File::FLAG_WRITE);
  return file.IsValid() && file.WriteAndCheck(0, base::as_byte_span(bytes));
}

Reply Transcribe(const base::FilePath& executable,
                 const base::DictValue& body,
                 const base::FilePath& directory,
                 int wake) {
  const auto* encoded = body.FindString("audio_b64");
  if (!encoded || !body.FindString("content_type") ||
      !StringsOrNull(body, {"filename", "language", "message_id"})) {
    return Error("invalid speech transcription payload");
  }
  const auto locale = Text(body, "language");
  if (!IsOptionValue(locale)) {
    return Error("invalid speech locale");
  }
  std::string audio;
  if (!base::Base64Decode(*encoded, &audio) || audio.empty()) {
    return Error("invalid or empty base64 audio payload");
  }

  const auto file = directory.Append("input").AddExtension(AudioExt(body));
  if (!WritePrivateFile(file, audio)) {
    return Error("could not prepare macOS Speech input");
  }
  const auto budget = base::Seconds(
      std::clamp<size_t>(audio.size() / 192'000 * 3 + 12, 20, 55));
  base::CommandLine command(executable);
  command.AppendArg("transcribe");
  command.AppendArg("--file");
  command.AppendArgPath(file);
  if (!locale.empty()) {
    command.AppendArg("--locale");
    command.AppendArg(locale);
  }
  auto result = RunSwift(command, budget, wake);
  if (!result || Text(*result, "transcript").empty() ||
      !result->FindString("model")) {
    return Error("macOS Speech transcription failed");
  }
  return {200, std::move(*result)};
}

Reply Synthesize(const base::FilePath& executable,
                 const base::DictValue& body,
                 const base::FilePath& directory,
                 int wake) {
  const auto* raw_rate = body.Find("rate");
  if (!StringsOrNull(body, {"voice", "model", "format", "message_id"}) ||
      (raw_rate && !raw_rate->is_none() && !body.FindDouble("rate"))) {
    return Error("invalid speech synthesis payload");
  }
  const auto text = Text(body, "text");
  const auto voice = Text(body, "voice");
  if (text.empty() || !IsOptionValue(voice)) {
    return Error("invalid speech text or voice");
  }
  const auto input = directory.Append("input.txt");
  const auto output = directory.Append("output.wav");
  if (!WritePrivateFile(input, text)) {
    return Error("could not prepare macOS Speech input");
  }
  base::CommandLine command(executable);
  command.AppendArg("synthesize");
  command.AppendArg("--text-file");
  command.AppendArgPath(input);
  command.AppendArg("--output");
  command.AppendArgPath(output);
  if (!voice.empty()) {
    command.AppendArg("--voice");
    command.AppendArg(voice);
  }
  if (auto rate = body.FindDouble("rate");
      rate && std::isfinite(*rate) && *rate > 0 &&
      *rate <= std::numeric_limits<float>::max()) {
    command.AppendArg("--rate");
    command.AppendArg(base::StringPrintf("%.3f", *rate));
  }
  auto result = RunSwift(
      command, base::Seconds(std::clamp<size_t>(text.size() / 80 + 8, 10, 70)),
      wake);
  std::string wave;
  if (!result ||
      !base::ReadFileToStringWithMaxSize(output, &wave, kMaxWaveBytes) ||
      wave.empty()) {
    return Error("macOS Speech synthesis failed");
  }
  result->Set("audio_b64", base::Base64Encode(wave));
  result->Set("content_type", "audio/wav");
  if (!result->FindString("message_id")) {
    if (const auto* id = body.FindString("message_id")) {
      result->Set("message_id", *id);
    } else {
      result->Set("message_id", base::Value());
    }
  }
  if (Text(*result, "model").empty()) {
    const auto requested = Text(body, "model");
    result->Set("model",
                requested.empty() ? "av_speech_synthesizer" : requested);
  }
  return {200, std::move(*result)};
}

Reply RunOperation(HostSpeechOperation operation, base::File& input, int wake) {
  const auto executable =
      HelperSpeechAudio().SpeechExecutable().value_or(base::FilePath());
  const bool exists =
      executable.IsAbsolute() &&
      [NSFileManager.defaultManager
          isExecutableFileAtPath:base::apple::FilePathToNSURL(executable).path];
  if (operation == HostSpeechOperation::kStatus) {
    return SpeechStatus(executable, exists, wake);
  }
  if (!exists) {
    return Error("macOS Speech helper not found");
  }
  const int64_t size = input.GetLength();
  if (size <= 0 || size > static_cast<int64_t>(kMaxHostSpeechRequestBytes)) {
    return Error("invalid speech request size");
  }
  std::string json(static_cast<size_t>(size), '\0');
  if (!input.ReadAndCheck(0, base::as_writable_byte_span(json))) {
    return Error("could not read the speech request");
  }
  auto body = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!body) {
    return Error("invalid speech JSON request");
  }
  json.clear();
  json.shrink_to_fit();
  base::ScopedTempDir files;
  if (!files.CreateUniqueTempDir()) {
    return Error("could not prepare private speech files");
  }
  return operation == HostSpeechOperation::kTranscribe
             ? Transcribe(executable, *body, files.GetPath(), wake)
             : Synthesize(executable, *body, files.GetPath(), wake);
}

}  // namespace

class SwiftSpeechJob : public base::RefCountedThreadSafe<SwiftSpeechJob> {
 public:
  SwiftSpeechJob(HostSpeechOperation operation,
                 SpeechFiles files,
                 base::ScopedFD wake)
      : operation_(operation),
        input_(std::move(files.request)),
        output_(std::move(files.response)),
        wake_(std::move(wake)) {}

  void Run() {
    @autoreleasepool {
      auto reply = RunOperation(operation_, input_, wake_.get());
      auto json = base::WriteJson(reply.body);
      if (!json || json->size() > kMaxHostSpeechResponseBytes) {
        reply = Error("macOS Speech response exceeded its size limit");
        json = base::WriteJson(reply.body);
      }
      const bool written =
          json && output_.WriteAndCheck(0, base::as_byte_span(*json));
      input_.Close();
      output_.Close();
      status_.store(written ? reply.status : -1, std::memory_order_release);
    }
  }

  int status() const { return status_.load(std::memory_order_acquire); }

 private:
  friend class base::RefCountedThreadSafe<SwiftSpeechJob>;
  ~SwiftSpeechJob() = default;

  const HostSpeechOperation operation_;
  base::File input_;
  base::File output_;
  base::ScopedFD wake_;
  std::atomic_int status_{0};
};

HostSpeechSession::HostSpeechSession() = default;

HostSpeechSession::~HostSpeechSession() {
  Cancel();
}

void HostSpeechSession::PruneRetiredJobs() {
  std::erase_if(retired_, [](const auto& job) { return job->status() != 0; });
}

bool HostSpeechSession::CanStart() {
  PruneRetiredJobs();
  // One detached job may finish while its replacement runs. Bound cleanup
  // work if callers connect and cancel faster than children can exit.
  return !job_ && retired_.size() < 2;
}

bool HostSpeechSession::Start(HostSpeechOperation operation,
                              SpeechFiles files) {
  base::ScopedFD wake;
  if (!CanStart() || !base::CreatePipe(&wake, &cancel_write_, true)) {
    return false;
  }
  job_ = base::MakeRefCounted<SwiftSpeechJob>(operation, std::move(files),
                                              std::move(wake));
  const auto job = job_;
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    job->Run();
  });
  return true;
}

Message HostSpeechSession::Poll(int id) {
  if (!job_) {
    return {Message::Kind::kError,
            id,
            {},
            base::DictValue().Set("code", "speech_request_absent")};
  }
  const int status = job_->status();
  if (!status) {
    return {
        Message::Kind::kResult, id, {}, base::DictValue().Set("pending", true)};
  }
  cancel_write_.reset();
  job_.reset();
  return {
      Message::Kind::kResult, id, {}, base::DictValue().Set("status", status)};
}

void HostSpeechSession::Cancel() {
  cancel_write_.reset();
  PruneRetiredJobs();
  if (job_) {
    // Do not wait for the detached worker or its files on the socket reader.
    retired_.push_back(std::move(job_));
  }
}

}  // namespace magican::helpers
