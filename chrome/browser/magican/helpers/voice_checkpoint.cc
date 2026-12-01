// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/voice_checkpoint.h"

#include <utility>

#include "base/base64.h"
#include "base/logging.h"
#include "base/uuid.h"

namespace magican::helpers {
namespace {

constexpr auto kVoiceIo = base::Milliseconds(500);

bool Accepted(const std::optional<Message>& result) {
  return result && result->kind == Message::Kind::kResult;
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

VoiceCheckpoint::VoiceCheckpoint(std::string duty,
                                 std::string wake_phrase,
                                 scoped_refptr<GestureQueue> gestures,
                                 bool show_transcript)
    : duty_(std::move(duty)),
      wake_phrase_(std::move(wake_phrase)),
      lease_(base::Uuid::GenerateRandomV4().AsLowercaseString()),
      gestures_(std::move(gestures)),
      show_transcript_(show_transcript) {}

VoiceCheckpoint::~VoiceCheckpoint() {
  if (transport_) {
    transport_->Close();
  }
  gestures_->Clear();
}

bool VoiceCheckpoint::Start(const Request& request) {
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
  gestures_->Clear();
  if (duty_ == "ptt" || duty_ == "wake" || duty_ == "note") {
    auto factory = GetBrowserVoiceTransportFactory();
    if (factory) {
      transport_ = factory.Run();
    }
    if (!transport_ && duty_ != "wake") {
      LOG(WARNING) << "Magican Live PTT browser transport is unavailable";
    }
  }
  if (duty_ == "wake" && !wake_phrase_.empty()) {
    // Restore only an explicit setting. The helper checks existing
    // authorization without requesting it, including after a crash.
    return request
        .Run("voice.wake.arm",
             base::DictValue().Set("lease", lease_).Set("phrase", wake_phrase_))
        .has_value();
  } else if (duty_ == "speech") {
    return request
        .Run("voice.speech.status", base::DictValue().Set("lease", lease_))
        .has_value();
  }
  return true;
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

bool VoiceCheckpoint::HandleGesture(VoiceGesture gesture,
                                    const Request& request,
                                    const SendEvent& event) {
  if (duty_ == "speech" && !show_transcript_) {
    return true;
  }
  if (duty_ == "speech" && gesture != VoiceGesture::kHoldStart) {
    if (gesture == VoiceGesture::kHoldRelease && !capturing_) {
      return true;
    }
    capturing_ = false;
    return request
        .Run(gesture == VoiceGesture::kCancel ? "voice.speech.cancel"
                                              : "voice.speech.transcribe",
             base::DictValue().Set("lease", lease_))
        .has_value();
  }
  if (gesture == VoiceGesture::kCancel) {
    starting_hold_.reset();
    capturing_ = false;
    if (transport_) {
      transport_->Close();
    }
    if (duty_ == "note") {
      uploading_note_ = false;
      note_wav_.clear();
      if (note_id_.empty()) {
        return true;
      }
      return request
          .Run("voice.note.cancel",
               base::DictValue()
                   .Set("lease", lease_)
                   .Set("note_id", std::exchange(note_id_, {})))
          .has_value();
    }
    if (!SendGesture(gesture, event)) {
      return false;
    }
    if (duty_ == "wake" && !wake_phrase_.empty()) {
      return request
          .Run("voice.wake.arm", base::DictValue()
                                     .Set("lease", lease_)
                                     .Set("phrase", wake_phrase_))
          .has_value();
    }
    return true;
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
      note_deadline_ = base::TimeTicks::Now() + base::Seconds(10);
      const auto result = request.Run(
          "voice.note.finish",
          base::DictValue().Set("lease", lease_).Set("note_id", note_id_));
      if (Accepted(result)) {
        transport_->NoteEvent(/*started=*/false);
      } else {
        pending_cancel_ = true;
      }
      return result.has_value();
    }
    return SendGesture(gesture, event);
  }
  if (starting_hold_.has_value() || capturing_ || !note_id_.empty() ||
      microphone_prompt_ || !gestures_->Holding()) {
    return true;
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
    const auto recording = request.Run("voice.speech.record",
                                       base::DictValue().Set("lease", lease_));
    capturing_ = Accepted(recording);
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
    pending_cancel_ = !capturing_;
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
  if (!Accepted(output) || (require_hold && !gestures_->Holding())) {
    transport_->Close();
    return true;
  }
  capturing_ = true;
  return SendGesture(VoiceGesture::kHoldStart, event);
}

bool VoiceCheckpoint::Poll(const Request& request, const SendEvent& event) {
  if (!active_ || (duty_ != "ptt" && duty_ != "speech" && duty_ != "wake" &&
                   duty_ != "note")) {
    return true;
  }
  if (std::exchange(wake_pending_, false) && !capturing_) {
    BeginTransport(/*require_hold=*/false);
  }
  if (pending_transcript_) {
    auto text = std::exchange(pending_transcript_, std::nullopt);
    if (!request.Run("surface.event",
                     base::DictValue()
                         .Set("label", "magician-notch-orb")
                         .Set("lease", "checkpoint")
                         .Set("event", "orb://caption")
                         .Set("payload", base::DictValue()
                                             .Set("role", "user")
                                             .Set("speaker_name", "You")
                                             .Set("text", std::move(*text))
                                             .Set("final_caption", true)))) {
      return false;
    }
  }
  if (!note_id_.empty() && base::TimeTicks::Now() >= note_deadline_) {
    if (capturing_) {
      if (!HandleGesture(VoiceGesture::kHoldRelease, request, event)) {
        return false;
      }
    } else {
      pending_cancel_ = true;
    }
  }
  if (std::exchange(pending_cancel_, false) &&
      !HandleGesture(VoiceGesture::kCancel, request, event)) {
    return false;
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
  if (!transport_) {
    return true;
  }
  if (transport_->state() == VoiceConnectionState::kFailed) {
    return HandleGesture(VoiceGesture::kCancel, request, event);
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
        method = "voice.output.begin";
        break;
      case VoiceOutput::Kind::kPcm:
        method = "voice.output.audio";
        if (next->data.empty() || next->data.size() > 28'000) {
          pending_cancel_ = true;
          return true;
        }
        params.Set("pcm", std::move(next->data));
        break;
      case VoiceOutput::Kind::kEnd:
        method = "voice.output.end";
        break;
      case VoiceOutput::Kind::kClear:
        method = "voice.output.clear";
        break;
      case VoiceOutput::Kind::kTranscript:
        uploading_note_ = false;
        note_id_.clear();
        if (show_transcript_) {
          pending_transcript_ = std::move(next->data);
        }
        continue;
    }
    auto reply = request.Run(method, std::move(params));
    if (!reply) {
      return false;
    }
    if (!Accepted(reply)) {
      pending_cancel_ = true;
      break;
    }
  }
  return true;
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
    pending_cancel_ = true;
    return;
  }
  note_wav_.append(part);
  if (*done) {
    uploading_note_ = transport_->SubmitNote(std::exchange(note_wav_, {}));
    note_deadline_ = base::TimeTicks::Now() + base::Seconds(122);
    pending_cancel_ = !uploading_note_;
  }
}

void VoiceCheckpoint::OnEvent(const Message& message) {
  const std::string* lease = message.payload.FindString("lease");
  if (!active_ || !lease || *lease != lease_) {
    return;
  }
  if (message.name == "voice.permission") {
    const std::string* target = message.payload.FindString("target");
    if (target && *target == "microphone") {
      microphone_prompt_ = false;
    }
  } else if (duty_ == "wake" && !wake_phrase_.empty() &&
             message.name == "voice.wake") {
    VLOG(1) << "Magican helper detected the configured wake phrase";
    wake_pending_ = true;
  } else if (duty_ == "note" && message.name == "voice.note.chunk") {
    ReceiveNoteChunk(message.payload);
  } else if (duty_ == "speech" && message.name == "voice.transcript") {
    const auto* transcript = message.payload.FindString("transcript");
    if (show_transcript_ && transcript && transcript->size() <= 8 * 1024) {
      pending_transcript_ = *transcript;
    }
  } else if (duty_ == "speech" && message.name == "voice.error") {
    capturing_ = false;
  } else if (message.name == "voice.error" && transport_) {
    pending_cancel_ = true;
  } else if (message.name == "voice.state" && capturing_ && transport_) {
    const auto* state = message.payload.FindString("state");
    if (state && *state == "released") {
      capturing_ = false;
      if (!transport_->Release(base::TimeTicks::Now() + kVoiceIo)) {
        pending_cancel_ = true;
      }
    }
  } else if (message.name == "voice.audio" && capturing_ && transport_) {
    const auto* pcm = message.payload.FindString("pcm");
    if (!pcm || pcm->empty() || pcm->size() > 1'280 ||
        !transport_->SendAudio(*pcm, base::TimeTicks::Now() + kVoiceIo)) {
      capturing_ = false;
      pending_cancel_ = true;
    }
  }
}

}  // namespace magican::helpers
