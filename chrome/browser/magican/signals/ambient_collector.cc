// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/ambient_collector.h"

#include <stddef.h>

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "chrome/browser/magican/signals/whatsapp_ring.h"

namespace magican::signals {

AmbientCollector::AmbientCollector(SendCallback send)
    : send_(std::move(send)) {}

AmbientCollector::~AmbientCollector() = default;

void AmbientCollector::Enqueue(base::DictValue signal,
                               scoped_refptr<Revocation> revocation) {
  if (revocation && revocation->data.IsSet()) {
    return;
  }
  const std::optional<std::string> json = base::WriteJson(signal);
  if (!json) {
    return;
  }
  const size_t bytes = json->size();
  // The oldest signal the 200 cap is about to drop no longer counts.
  const size_t leaving = queue_.size() >= kMaxQueue ? queue_.front().bytes : 0;
  if (queued_bytes_ - leaving + bytes > kMaxQueueBytes) {
    VLOG(1) << "ambient: signal dropped, queue full";
    return;
  }
  queue_.push_back({std::move(signal), bytes, std::move(revocation)});
  queued_bytes_ += bytes;
  while (queue_.size() > kMaxQueue) {
    queued_bytes_ -= queue_.front().bytes;
    queue_.pop_front();
  }
  if (!timer_.IsRunning()) {
    // Unretained: the timer is a member, so it never outlives `this`.
    timer_.Start(FROM_HERE, kFlushPeriod,
                 base::BindRepeating(&AmbientCollector::Flush,
                                     base::Unretained(this)));
  }
}

void AmbientCollector::DiscardRevoked() {
  for (auto it = queue_.begin(); it != queue_.end();) {
    if (it->revocation && it->revocation->data.IsSet()) {
      queued_bytes_ -= it->bytes;
      it = queue_.erase(it);
    } else {
      ++it;
    }
  }
  if (queue_.empty()) {
    timer_.Stop();
  }
}

void AmbientCollector::Flush() {
  DiscardRevoked();
  if (queue_.empty()) {
    timer_.Stop();
    return;
  }
  const size_t count = std::min(kBatchSize, queue_.size());
  base::ListValue signals;
  for (size_t i = 0; i < count; ++i) {
    signals.Append(queue_[i].signal.Clone());
  }
  base::DictValue params;
  params.Set("signals", std::move(signals));
  params.Set("client_queue_depth", static_cast<int>(queue_.size()));
  if (!send_.Run(kAmbientSignalsBatchEvent, params)) {
    // Kept for the next tick, as a failed POST was (:97-100). Counts only:
    // never URLs or titles (contract v1 §2).
    VLOG(1) << "ambient: no control connection, " << queue_.size()
            << " queued";
    return;
  }
  // Nothing can enqueue during the synchronous send, so the first `count`
  // are exactly the ones sent (:91-96).
  for (size_t i = 0; i < count; ++i) {
    queued_bytes_ -= queue_[i].bytes;
  }
  queue_.erase(queue_.begin(),
               queue_.begin() + static_cast<ptrdiff_t>(count));
  VLOG(1) << "ambient: " << count << " sent, " << queue_.size() << " queued";
  if (queue_.empty()) {
    timer_.Stop();
  }
}

}  // namespace magican::signals
