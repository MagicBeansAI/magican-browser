// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/ambient_collector.h"

#include <stddef.h>

#include <algorithm>
#include <utility>

#include "base/functional/bind.h"
#include "base/logging.h"
#include "chrome/browser/magican/signals/whatsapp_ring.h"

namespace magican::signals {

AmbientCollector::AmbientCollector(SendCallback send)
    : send_(std::move(send)) {}

AmbientCollector::~AmbientCollector() = default;

void AmbientCollector::Enqueue(base::DictValue signal) {
  queue_.push_back(std::move(signal));
  while (queue_.size() > kMaxQueue) {
    queue_.pop_front();
  }
  if (!timer_.IsRunning()) {
    // Unretained: the timer is a member, so it never outlives `this`.
    timer_.Start(FROM_HERE, kFlushPeriod,
                 base::BindRepeating(&AmbientCollector::Flush,
                                     base::Unretained(this)));
  }
}

void AmbientCollector::Flush() {
  if (queue_.empty()) {
    timer_.Stop();
    return;
  }
  const size_t count = std::min(kBatchSize, queue_.size());
  base::ListValue signals;
  for (size_t i = 0; i < count; ++i) {
    signals.Append(queue_[i].Clone());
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
  queue_.erase(queue_.begin(),
               queue_.begin() + static_cast<ptrdiff_t>(count));
  VLOG(1) << "ambient: " << count << " sent, " << queue_.size() << " queued";
  if (queue_.empty()) {
    timer_.Stop();
  }
}

}  // namespace magican::signals
