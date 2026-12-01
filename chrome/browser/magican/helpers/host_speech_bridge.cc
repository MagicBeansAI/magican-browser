// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/host_speech_bridge.h"

#include <array>
#include <utility>

#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/no_destructor.h"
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

class HostSpeechQueue : public base::RefCountedThreadSafe<HostSpeechQueue> {
 public:
  HostSpeechQueue() = default;

  scoped_refptr<HostSpeechJob> Submit(HostSpeechOperation operation,
                                      std::string_view body) {
    base::AutoLock lock(lock_);
    if (!connected_ || active_) {
      return nullptr;
    }
    active_ = base::MakeRefCounted<HostSpeechJob>(operation, body);
    taken_ = false;
    return active_;
  }

  scoped_refptr<HostSpeechJob> Take() {
    base::AutoLock lock(lock_);
    if (!active_ || taken_) {
      return nullptr;
    }
    taken_ = true;
    return active_;
  }

  void Finish(HostSpeechReply reply) {
    scoped_refptr<HostSpeechJob> finished;
    {
      base::AutoLock lock(lock_);
      finished = std::move(active_);
    }
    if (finished) {
      finished->Complete(std::move(reply));
    }
  }

  void Disconnect() {
    {
      base::AutoLock lock(lock_);
      connected_ = false;
    }
    Finish({0, {}});
  }

 private:
  friend class base::RefCountedThreadSafe<HostSpeechQueue>;
  ~HostSpeechQueue() = default;

  base::Lock lock_;
  bool connected_ GUARDED_BY(lock_) = true;
  bool taken_ GUARDED_BY(lock_) = false;
  scoped_refptr<HostSpeechJob> active_ GUARDED_BY(lock_);
};

namespace {

constexpr size_t SlotIndex(bool status_slot) {
  return status_slot ? 1u : 0u;
}

struct Registration {
  base::Lock lock;
  std::array<scoped_refptr<HostSpeechQueue>, 2> queues GUARDED_BY(lock);
};

Registration& Published() {
  static base::NoDestructor<Registration> registration;
  return *registration;
}

}  // namespace

HostSpeechJob::HostSpeechJob(HostSpeechOperation operation,
                             std::string_view body)
    : operation_(operation),
      deadline_(base::TimeTicks::Now() + Budget(operation)),
      body_(body) {}

HostSpeechJob::~HostSpeechJob() = default;

void HostSpeechJob::Cancel() {
  cancelled_.store(true, std::memory_order_relaxed);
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
    queue =
        published.queues[SlotIndex(operation == HostSpeechOperation::kStatus)];
  }
  return queue ? queue->Submit(operation, body) : nullptr;
}

HostSpeechClient::HostSpeechClient(bool status_slot)
    : status_slot_(status_slot),
      queue_(base::MakeRefCounted<HostSpeechQueue>()) {
  auto& published = Published();
  base::AutoLock lock(published.lock);
  published.queues[SlotIndex(status_slot_)] = queue_;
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
    auto& published_slot = published.queues[SlotIndex(status_slot_)];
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

  if (active_->cancelled_.load(std::memory_order_relaxed) ||
      base::TimeTicks::Now() >= active_->deadline()) {
    const bool connected =
        request
            .Run("speech.cancel", base::DictValue().Set("status", status_slot_))
            .has_value();
    Finish({0, {}});
    return connected;
  }
  if (base::TimeTicks::Now() < next_poll_) {
    return true;
  }
  next_poll_ = base::TimeTicks::Now() + base::Milliseconds(100);
  auto status =
      request.Run("speech.poll", base::DictValue().Set("status", status_slot_));
  if (!status) {
    return false;
  }
  if (status->kind == Message::Kind::kResult &&
      status->payload.FindBool("pending").value_or(false)) {
    return true;
  }
  const int http_status = status->payload.FindInt("status").value_or(0);
  auto body = status->kind == Message::Kind::kResult &&
                      (http_status == 200 || http_status == 500)
                  ? ReadResponse(response_)
                  : std::nullopt;
  Finish(body ? HostSpeechReply{http_status, std::move(*body)}
              : HostSpeechReply{0, {}});
  return true;
}

}  // namespace magican::helpers
