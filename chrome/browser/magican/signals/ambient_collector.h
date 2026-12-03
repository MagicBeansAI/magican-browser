// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SIGNALS_AMBIENT_COLLECTOR_H_
#define CHROME_BROWSER_MAGICAN_SIGNALS_AMBIENT_COLLECTOR_H_

#include <stddef.h>

#include <string_view>
#include <utility>

#include "base/containers/circular_deque.h"
#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/synchronization/atomic_flag.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"

namespace magican::signals {

// The native ambient_collector.js (meetable_bot a61d33085, :28-139): a
// bounded in-memory queue of ambient signals, sent in batches as
// Magican.ambientSignalsBatch events on Magician's control connection
// (contract browser.sock v1 §14). A batch counts as delivered once it is
// written to at least one control connection (C1 decision 2). UI thread.
class AmbientCollector {
 public:
  static constexpr size_t kMaxQueue = 200;        // :31
  static constexpr size_t kBatchSize = 40;        // :32
  static constexpr base::TimeDelta kFlushPeriod = base::Seconds(30);  // :33
  // The extension's queue lived in chrome.storage.local, whose 10 MiB quota
  // (QUOTA_BYTES; the manifest has no unlimitedStorage) made a write that
  // grew it past that fail, losing the new signal (:58-64). The same bound,
  // on the signals' JSON size, keeps a page's huge title from growing the
  // browser's memory or the batch event without limit.
  static constexpr size_t kMaxQueueBytes = 10 * 1024 * 1024;

  // Sends one event; false when no control connection took it.
  using SendCallback = base::RepeatingCallback<bool(std::string_view method,
                                                    const base::DictValue&)>;

  explicit AmbientCollector(SendCallback send);
  AmbientCollector(const AmbientCollector&) = delete;
  AmbientCollector& operator=(const AmbientCollector&) = delete;
  ~AmbientCollector();

  // Queues one signal, dropping the oldest past kMaxQueue (:66-72), and
  // starts the 30 s tick if it is not running. A signal that would take the
  // queue past kMaxQueueBytes is dropped instead.
  using Revocation = base::RefCountedData<base::AtomicFlag>;
  void Enqueue(base::DictValue signal,
               scoped_refptr<Revocation> revocation = nullptr);
  void DiscardRevoked();

  // One tick (:74-101): sends the first kBatchSize signals with the queue
  // depth; drops them only if the send was taken. Stops the tick once the
  // queue is empty.
  void Flush();

  size_t queue_size() const { return queue_.size(); }
  size_t queued_bytes() const { return queued_bytes_; }
  bool ticking() const { return timer_.IsRunning(); }

 private:
  SendCallback send_;
  struct QueuedSignal {
    base::DictValue signal;
    size_t bytes;
    scoped_refptr<Revocation> revocation;
  };
  base::circular_deque<QueuedSignal> queue_;
  size_t queued_bytes_ = 0;
  base::RepeatingTimer timer_;
};

}  // namespace magican::signals

#endif  // CHROME_BROWSER_MAGICAN_SIGNALS_AMBIENT_COLLECTOR_H_
