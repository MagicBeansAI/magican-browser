// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_READ_COALESCER_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_READ_COALESCER_H_

#include <utility>
#include <vector>

#include "base/functional/callback.h"

namespace magican::runtime {

// At most one read of a kind in flight (self r1 m4). The first caller
// starts the read; a caller that comes while it runs waits for its answer
// instead of starting another. `Reply` needs a Clone() method. One sequence.
template <typename Reply>
class ReadCoalescer {
 public:
  using Callback = base::OnceCallback<void(Reply)>;

  ReadCoalescer() = default;
  ReadCoalescer(const ReadCoalescer&) = delete;
  ReadCoalescer& operator=(const ReadCoalescer&) = delete;
  ~ReadCoalescer() = default;

  // Queues `callback`. True when no read was in flight: the caller then
  // starts one, and ends it with Finish() or Abandon().
  [[nodiscard]] bool Join(Callback callback) {
    waiters_.push_back(std::move(callback));
    return waiters_.size() == 1;
  }

  bool in_flight() const { return !waiters_.empty(); }

  // Ends the read, then answers every waiter with a copy of `reply`, in the
  // order they joined. A caller that joins from one of those callbacks
  // starts a new read.
  void Finish(const Reply& reply) {
    std::vector<Callback> waiters;
    waiters.swap(waiters_);
    for (Callback& waiter : waiters) {
      std::move(waiter).Run(reply.Clone());
    }
  }

  // Ends a read whose task was refused (only at shutdown). Its waiters are
  // dropped unanswered, as the refused task drops its reply.
  void Abandon() { waiters_.clear(); }

 private:
  std::vector<Callback> waiters_;
};

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_READ_COALESCER_H_
