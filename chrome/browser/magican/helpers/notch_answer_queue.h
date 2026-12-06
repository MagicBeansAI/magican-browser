// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_NOTCH_ANSWER_QUEUE_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_NOTCH_ANSWER_QUEUE_H_

#include <deque>
#include <optional>
#include <string>
#include <string_view>

#include "base/containers/flat_map.h"
#include "base/values.h"

namespace magican::helpers {

// Main-thread queue for one signed helper connection. Only the current
// notification publisher supplies the addresses of Attention items.
class NotchAnswerQueue {
 public:
  NotchAnswerQueue();
  ~NotchAnswerQueue();

  void Publish(base::ListValue inbox);
  base::ListValue VisibleInbox() const;
  bool Enqueue(const base::DictValue& gesture);
  base::ListValue Drain();
  std::optional<std::string> TakeOpenTarget(std::string_view id,
                                            std::string_view attempt);
  bool Settle(std::string_view id, std::string_view attempt, bool ok);
  bool Expire(std::string_view id, std::string_view attempt);
  void Clear();

 private:
  enum class Phase { kQueued, kDrained, kSettled };
  struct Delivery {
    std::string correlation;
    std::string attempt;
    Phase phase;
    bool terminal;
    bool opening = false;
  };

  base::ListValue inbox_;
  std::deque<base::DictValue> pending_;
  base::flat_map<std::string, Delivery> deliveries_;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_NOTCH_ANSWER_QUEUE_H_
