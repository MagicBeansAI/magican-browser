// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_NOTCH_ANSWER_QUEUE_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_NOTCH_ANSWER_QUEUE_H_

#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/flat_map.h"
#include "base/containers/flat_set.h"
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

  struct NotificationTarget {
    std::string id;
    std::string correlation;
    bool operator==(const NotificationTarget&) const = default;
  };
  std::optional<NotificationTarget> SelectNotificationTarget(
      const std::optional<NotificationTarget>& previous) const;
  bool EnqueueNotificationOpen(const base::DictValue& gesture);
  base::ListValue Drain();
  // This is the native gesture's commit point. It returns one immutable
  // target for browser dispatch while the Notify document is current.
  std::optional<std::string> CommitOpen(std::string_view id,
                                        std::string_view attempt,
                                        bool system_notifications_enabled = true);
  bool Settle(std::string_view id, std::string_view attempt, bool ok);
  enum class Expiry { kNone, kUndelivered, kOpenUnconfirmed };
  Expiry Expire(std::string_view id, std::string_view attempt);
  struct UnconfirmedOpen {
    std::string item;
    std::string attempt;
  };
  std::vector<UnconfirmedOpen> RetireDocument();
  void Clear();

 private:
  bool Enqueue(const base::DictValue& gesture, bool from_system_notification);
  enum class Phase { kQueued, kDrained, kSettled };
  struct Delivery {
    std::string correlation;
    std::string attempt;
    Phase phase;
    bool terminal;
    bool from_system_notification;
    bool opening = false;
  };

  base::ListValue inbox_;
  std::deque<base::DictValue> pending_;
  base::flat_map<std::string, Delivery> deliveries_;
  base::flat_set<std::string> committed_opens_;
  std::deque<std::string> committed_order_;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_NOTCH_ANSWER_QUEUE_H_
