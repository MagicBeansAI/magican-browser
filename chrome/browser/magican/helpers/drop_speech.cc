// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/drop_speech.h"

#include <utility>

#include "base/no_destructor.h"
#include "base/synchronization/lock.h"
#include "base/task/bind_post_task.h"
#include "base/uuid.h"

namespace magican::helpers {

class DropSpeechQueue : public base::RefCountedThreadSafe<DropSpeechQueue> {
 public:
  explicit DropSpeechQueue(base::RepeatingClosure wake)
      : wake_(std::move(wake)) {}

  scoped_refptr<DropSpeechCapture> Begin(DropSpeechCapture::Reply reply) {
    base::AutoLock lock(lock_);
    if (closed_ || capture_) {
      return nullptr;
    }
    capture_ = base::WrapRefCounted(new DropSpeechCapture(
        wake_, base::BindPostTaskToCurrentDefault(std::move(reply))));
    wake_.Run();
    return capture_;
  }

  scoped_refptr<DropSpeechCapture> Get() {
    base::AutoLock lock(lock_);
    return capture_;
  }

  bool HasCapture() {
    base::AutoLock lock(lock_);
    return static_cast<bool>(capture_);
  }

  void Finish(std::string transcript, bool close = false) {
    scoped_refptr<DropSpeechCapture> finished;
    {
      base::AutoLock lock(lock_);
      closed_ |= close;
      finished = std::move(capture_);
    }
    if (finished) {
      if (finished->intent_.load() != DropSpeechCapture::Intent::kReleased) {
        transcript.clear();
      }
      std::move(finished->reply_).Run(std::move(transcript));
    }
  }

 private:
  friend class base::RefCountedThreadSafe<DropSpeechQueue>;
  ~DropSpeechQueue() = default;
  const base::RepeatingClosure wake_;
  base::Lock lock_;
  bool closed_ GUARDED_BY(lock_) = false;
  scoped_refptr<DropSpeechCapture> capture_ GUARDED_BY(lock_);
};

namespace {

struct Registration {
  base::Lock lock;
  scoped_refptr<DropSpeechQueue> queue GUARDED_BY(lock);
};

Registration& Registry() {
  static base::NoDestructor<Registration> registration;
  return *registration;
}

bool Accepted(const std::optional<Message>& reply) {
  return reply && reply->kind == Message::Kind::kResult;
}

}  // namespace

DropSpeechCapture::DropSpeechCapture(base::RepeatingClosure wake, Reply reply)
    : wake_(std::move(wake)), reply_(std::move(reply)) {}
DropSpeechCapture::~DropSpeechCapture() = default;

void DropSpeechCapture::Release() {
  Intent expected = Intent::kHeld;
  if (intent_.compare_exchange_strong(expected, Intent::kReleased)) {
    wake_.Run();
  }
}

void DropSpeechCapture::Cancel() {
  if (intent_.exchange(Intent::kCancelled) != Intent::kCancelled) {
    wake_.Run();
  }
}

scoped_refptr<DropSpeechCapture> BeginDropSpeech(
    DropSpeechCapture::Reply reply) {
  auto& registry = Registry();
  base::AutoLock lock(registry.lock);
  return registry.queue ? registry.queue->Begin(std::move(reply)) : nullptr;
}

DropSpeechWorker::DropSpeechWorker(base::RepeatingClosure wake)
    : queue_(base::MakeRefCounted<DropSpeechQueue>(std::move(wake))) {
  auto& registry = Registry();
  base::AutoLock lock(registry.lock);
  registry.queue = queue_;
}

bool DropSpeechWorker::queued() {
  return queue_->HasCapture();
}

DropSpeechWorker::~DropSpeechWorker() {
  auto& registry = Registry();
  {
    base::AutoLock lock(registry.lock);
    if (registry.queue == queue_) {
      registry.queue.reset();
    }
  }
  queue_->Finish({}, /*close=*/true);
}

bool DropSpeechWorker::Finish(const Request& request) {
  bool connected = true;
  if (!lease_.empty()) {
    connected = Accepted(
        request.Run("voice.release", base::DictValue().Set("lease", lease_)));
    lease_.clear();
  }
  phase_ = Phase::kIdle;
  capture_.reset();
  auto transcript = std::exchange(transcript_, std::nullopt);
  queue_->Finish(transcript.value_or(std::string()));
  return connected;
}

bool DropSpeechWorker::Poll(const Request& request) {
  using Intent = DropSpeechCapture::Intent;
  if (!capture_) {
    capture_ = queue_->Get();
    if (!capture_) {
      return true;
    }
    if (capture_->intent_.load() != Intent::kHeld) {
      return Finish(request);
    }
    const auto lease = base::Uuid::GenerateRandomV4().AsLowercaseString();
    auto acquire = request.Run(
        "voice.acquire",
        base::DictValue().Set("lease", lease).Set("duty", "speech"));
    if (!Accepted(acquire)) {
      return Finish(request) && acquire.has_value();
    }
    lease_ = lease;
    auto mic =
        request.Run("voice.mic.status", base::DictValue().Set("lease", lease_));
    const auto* permission =
        mic ? mic->payload.FindString("microphone") : nullptr;
    if (!Accepted(mic) || !permission ||
        capture_->intent_.load() != Intent::kHeld) {
      return Finish(request) && mic.has_value();
    }
    if (*permission != "granted") {
      const bool connected = *permission != "unknown" ||
                             request
                                 .Run("voice.mic.authorize",
                                      base::DictValue().Set("lease", lease_))
                                 .has_value();
      return Finish(request) && connected;
    }
    auto start = request.Run("voice.speech.record",
                             base::DictValue().Set("lease", lease_));
    if (!Accepted(start)) {
      return Finish(request) && start.has_value();
    }
    phase_ = Phase::kRecording;
    deadline_ = base::TimeTicks::Now() + base::Seconds(30);
  }

  const auto intent = capture_->intent_.load();
  if (intent == Intent::kCancelled || transcript_ ||
      base::TimeTicks::Now() >= deadline_) {
    return Finish(request);
  }
  if (phase_ == Phase::kRecording && intent == Intent::kReleased) {
    phase_ = Phase::kTranscribing;
    deadline_ = base::TimeTicks::Now() + base::Seconds(50);
    const auto result = request.Run("voice.speech.transcribe",
                                    base::DictValue().Set("lease", lease_));
    if (!Accepted(result)) {
      return Finish(request) && result.has_value();
    }
  }
  return true;
}

void DropSpeechWorker::OnEvent(const Message& message) {
  const auto* lease = message.payload.FindString("lease");
  if (transcript_ || lease_.empty() || !lease || *lease != lease_) {
    return;
  }
  if (message.name == "voice.error") {
    transcript_.emplace();
  } else if (phase_ == Phase::kTranscribing &&
             message.name == "voice.transcript") {
    const auto* text = message.payload.FindString("transcript");
    transcript_ = text && text->size() <= 8192 ? *text : std::string();
  }
}

}  // namespace magican::helpers
