// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/host_speech_bridge.h"

#include <unistd.h>

#include <array>
#include <utility>

#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/no_destructor.h"
#include "base/posix/eintr_wrapper.h"
#include "base/synchronization/lock.h"

namespace magican::helpers {
namespace {

base::TimeDelta Budget(HostSpeechOperation operation) {
  switch (operation) {
    case HostSpeechOperation::kStatus:
      return base::Seconds(8);
    case HostSpeechOperation::kTranscribe:
      return base::Seconds(62);
    case HostSpeechOperation::kSynthesize:
      return base::Seconds(77);
  }
}

struct Transfer {
  base::File request;
  base::File response_writer;
  base::File response_reader;
};

std::optional<Transfer> MakeTransfer(std::string_view body) {
  base::ScopedTempDir directory;
  if (!directory.CreateUniqueTempDir()) {
    return std::nullopt;
  }
  const auto input = directory.GetPath().Append("request");
  const auto output = directory.GetPath().Append("response");
  base::File writer(input, base::File::FLAG_CREATE | base::File::FLAG_WRITE);
  if (!writer.IsValid() ||
      (!body.empty() && !writer.WriteAndCheck(0, base::as_byte_span(body)))) {
    return std::nullopt;
  }
  writer.Close();
  Transfer files{
      base::File(input, base::File::FLAG_OPEN | base::File::FLAG_READ),
      base::File(output, base::File::FLAG_CREATE | base::File::FLAG_WRITE),
      base::File(output, base::File::FLAG_OPEN | base::File::FLAG_READ)};
  // Pass only anonymous open files. A process on either side never needs to
  // resolve a path supplied by the other side.
  if (!files.request.IsValid() || !files.response_writer.IsValid() ||
      !files.response_reader.IsValid() || !base::DeleteFile(input) ||
      !base::DeleteFile(output)) {
    return std::nullopt;
  }
  return files;
}

std::optional<std::string> ReadResponse(base::File& file) {
  const int64_t length = file.GetLength();
  if (length <= 0 ||
      length > static_cast<int64_t>(kMaxHostSpeechResponseBytes)) {
    return std::nullopt;
  }
  std::string bytes(static_cast<size_t>(length), '\0');
  if (!file.ReadAndCheck(0, base::as_writable_byte_span(bytes))) {
    return std::nullopt;
  }
  return bytes;
}

}  // namespace

HostSpeechWake::HostSpeechWake() {
  if (!base::CreatePipe(&read_, &write_, /*non_blocking=*/true)) {
    read_.reset();
    write_.reset();
  }
}

HostSpeechWake::~HostSpeechWake() = default;

void HostSpeechWake::Signal() const {
  constexpr char kByte = 'w';
  if (write_.is_valid()) {
    // EAGAIN means the supervisor already has a pending wake.
    const auto written = HANDLE_EINTR(write(write_.get(), &kByte, 1));
    static_cast<void>(written);
  }
}

void HostSpeechWake::Drain() const {
  if (!read_.is_valid()) {
    return;
  }
  std::array<char, 32> bytes;
  while (HANDLE_EINTR(read(read_.get(), bytes.data(), bytes.size())) > 0) {
  }
}

class HostSpeechQueue : public base::RefCountedThreadSafe<HostSpeechQueue> {
 public:
  explicit HostSpeechQueue(scoped_refptr<HostSpeechWake> wake)
      : wake_(std::move(wake)) {}

  scoped_refptr<HostSpeechJob> Submit(HostSpeechOperation operation,
                                      std::string_view body) {
    base::AutoLock lock(lock_);
    ExpirePendingLocked();
    if (!connected_ || pending_) {
      return nullptr;
    }
    auto job = base::MakeRefCounted<HostSpeechJob>(operation, body, wake_);
    if (current_) {
      pending_ = job;
      pending_deadline_ = base::TimeTicks::Now() + base::Seconds(2);
    } else {
      current_ = job;
    }
    wake_->Signal();
    return job;
  }

  scoped_refptr<HostSpeechJob> Take() {
    base::AutoLock lock(lock_);
    ExpirePendingLocked();
    return current_;
  }

  void ExpirePending() {
    base::AutoLock lock(lock_);
    ExpirePendingLocked();
  }

  void Finish(HostSpeechReply reply) {
    scoped_refptr<HostSpeechJob> finished;
    {
      base::AutoLock lock(lock_);
      ExpirePendingLocked();
      finished = std::exchange(current_, std::move(pending_));
      if (current_) {
        wake_->Signal();
      }
    }
    if (finished) {
      finished->Complete(std::move(reply));
    }
  }

  void Disconnect() {
    base::AutoLock lock(lock_);
    connected_ = false;
    if (current_) {
      current_->Complete({0, {}});
      current_.reset();
    }
    if (pending_) {
      pending_->Complete({0, {}});
      pending_.reset();
    }
  }

 private:
  friend class base::RefCountedThreadSafe<HostSpeechQueue>;
  ~HostSpeechQueue() = default;

  void ExpirePendingLocked() EXCLUSIVE_LOCKS_REQUIRED(lock_) {
    if (pending_ && (pending_->cancelled_.load(std::memory_order_relaxed) ||
                     base::TimeTicks::Now() >= pending_deadline_)) {
      pending_->Complete({0, {}});
      pending_.reset();
    }
  }

  const scoped_refptr<HostSpeechWake> wake_;
  base::Lock lock_;
  bool connected_ GUARDED_BY(lock_) = true;
  scoped_refptr<HostSpeechJob> current_ GUARDED_BY(lock_);
  scoped_refptr<HostSpeechJob> pending_ GUARDED_BY(lock_);
  base::TimeTicks pending_deadline_ GUARDED_BY(lock_);
};

namespace {

struct Registration {
  base::Lock lock;
  std::array<scoped_refptr<HostSpeechQueue>, kHostSpeechOperations.size()>
      queues GUARDED_BY(lock);
};

Registration& Published() {
  static base::NoDestructor<Registration> registration;
  return *registration;
}

}  // namespace

HostSpeechJob::HostSpeechJob(HostSpeechOperation operation,
                             std::string_view body,
                             scoped_refptr<HostSpeechWake> wake)
    : operation_(operation),
      wake_(std::move(wake)),
      deadline_(base::TimeTicks::Now() + Budget(operation)),
      body_(body) {}

HostSpeechJob::~HostSpeechJob() = default;

void HostSpeechJob::Cancel() {
  cancelled_.store(true, std::memory_order_relaxed);
  wake_->Signal();
}

bool HostSpeechJob::Wait(base::TimeDelta timeout) {
  return done_.TimedWait(timeout);
}

HostSpeechReply HostSpeechJob::TakeReply() {
  return std::move(reply_);
}

void HostSpeechJob::Complete(HostSpeechReply reply) {
  reply_ = std::move(reply);
  done_.Signal();
}

scoped_refptr<HostSpeechJob> SubmitHostSpeech(HostSpeechOperation operation,
                                              std::string_view body) {
  if (body.size() > kMaxHostSpeechRequestBytes) {
    return nullptr;
  }
  scoped_refptr<HostSpeechQueue> queue;
  {
    auto& published = Published();
    base::AutoLock lock(published.lock);
    queue = published.queues[HostSpeechSlot(operation)];
  }
  return queue ? queue->Submit(operation, body) : nullptr;
}

HostSpeechClient::HostSpeechClient(HostSpeechOperation operation,
                                   scoped_refptr<HostSpeechWake> wake)
    : operation_(operation),
      queue_(base::MakeRefCounted<HostSpeechQueue>(std::move(wake))) {
  auto& published = Published();
  base::AutoLock lock(published.lock);
  published.queues[HostSpeechSlot(operation_)] = queue_;
}

HostSpeechClient::~HostSpeechClient() {
  Disconnect();
}

void HostSpeechClient::Disconnect() {
  if (!queue_) {
    return;
  }
  {
    auto& published = Published();
    base::AutoLock lock(published.lock);
    auto& published_slot = published.queues[HostSpeechSlot(operation_)];
    if (published_slot == queue_) {
      published_slot.reset();
    }
  }
  queue_->Disconnect();
  queue_.reset();
}

void HostSpeechClient::Finish(HostSpeechReply reply) {
  response_.Close();
  active_.reset();
  queue_->Finish(std::move(reply));
}

bool HostSpeechClient::Poll(Channel& channel, const Request& request) {
  if (!active_) {
    active_ = queue_->Take();
    if (!active_) {
      return true;
    }
    if (active_->cancelled_.load(std::memory_order_relaxed) ||
        base::TimeTicks::Now() >= active_->deadline()) {
      Finish({0, {}});
      return true;
    }
    auto files = MakeTransfer(std::exchange(active_->body_, {}));
    if (!files) {
      Finish({0, {}});
      return true;
    }
    if (active_->cancelled_.load(std::memory_order_relaxed) ||
        base::TimeTicks::Now() >= active_->deadline()) {
      Finish({0, {}});
      return true;
    }
    const auto prepared = request.Run(
        "speech.prepare",
        base::DictValue().Set("operation",
                              HostSpeechOperationName(active_->operation_)));
    if (!prepared) {
      return false;
    }
    if (prepared->kind != Message::Kind::kResult) {
      Finish({0, {}});
      return true;
    }
    if (!prepared->payload.empty()) {
      return false;
    }
    if (!channel.SendSpeechFiles(
            files->request.GetPlatformFile(),
            files->response_writer.GetPlatformFile(),
            base::TimeTicks::Now() + base::Milliseconds(750))) {
      return false;
    }
    response_ = std::move(files->response_reader);
    next_poll_ = base::TimeTicks::Now() + base::Milliseconds(50);
    return true;
  }

  queue_->ExpirePending();
  const auto* operation = HostSpeechOperationName(operation_);
  if (active_->cancelled_.load(std::memory_order_relaxed) ||
      base::TimeTicks::Now() >= active_->deadline()) {
    const bool connected =
        request
            .Run("speech.cancel", base::DictValue().Set("operation", operation))
            .has_value();
    Finish({0, {}});
    return connected;
  }
  if (base::TimeTicks::Now() < next_poll_) {
    return true;
  }
  next_poll_ = base::TimeTicks::Now() + base::Milliseconds(100);
  auto status =
      request.Run("speech.poll", base::DictValue().Set("operation", operation));
  if (!status) {
    return false;
  }
  if (status->kind == Message::Kind::kResult &&
      status->payload.FindBool("pending").value_or(false)) {
    return true;
  }
  const int http_status = status->payload.FindInt("status").value_or(0);
  auto body =
      status->kind == Message::Kind::kResult &&
              (http_status == 200 || http_status == 500 || http_status == 503)
          ? ReadResponse(response_)
          : std::nullopt;
  Finish(body ? HostSpeechReply{http_status, std::move(*body)}
              : HostSpeechReply{0, {}});
  return true;
}

}  // namespace magican::helpers
