// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/notch_answer_queue.h"

#include <algorithm>
#include <cstddef>
#include <utility>

#include "base/uuid.h"

namespace magican::helpers {
namespace {

constexpr std::ptrdiff_t kMaxOutstandingAnswers = 32;
constexpr size_t kRecentCommittedOpens = 256;

const base::DictValue* FindItem(const base::ListValue& inbox,
                                std::string_view id) {
  for (const auto& entry : inbox) {
    const auto* item = entry.GetIfDict();
    const auto* key = item ? item->FindString("id") : nullptr;
    if (key && *key == id) {
      return item;
    }
  }
  return nullptr;
}

bool IsNotificationPending(const base::DictValue& item) {
  return item.FindBool("systemPending").value_or(false);
}

}  // namespace

NotchAnswerQueue::NotchAnswerQueue() = default;
NotchAnswerQueue::~NotchAnswerQueue() = default;

void NotchAnswerQueue::Publish(base::ListValue inbox) {
  inbox_ = std::move(inbox);
  const auto still_current = [&](std::string_view id, const Delivery& delivery) {
    const auto* item = FindItem(inbox_, id);
    const auto* target = item ? item->FindString("correlationId") : nullptr;
    return target && *target == delivery.correlation &&
           (!delivery.from_system_notification || IsNotificationPending(*item));
  };
  std::erase_if(pending_, [&](const base::DictValue& answer) {
    const auto& id = *answer.FindString("id");
    const auto delivery = deliveries_.find(id);
    return delivery == deliveries_.end() || !still_current(id, delivery->second);
  });
  for (auto it = deliveries_.begin(); it != deliveries_.end();) {
    if (!still_current(it->first, it->second)) {
      it = deliveries_.erase(it);
    } else {
      ++it;
    }
  }
}

base::ListValue NotchAnswerQueue::VisibleInbox() const {
  base::ListValue visible;
  for (const auto& entry : inbox_) {
    const auto* item = entry.GetIfDict();
    const auto* id = item ? item->FindString("id") : nullptr;
    if (!id) {
      continue;
    }
    const auto delivery = deliveries_.find(*id);
    if (delivery == deliveries_.end() ||
        delivery->second.phase != Phase::kSettled) {
      visible.Append(entry.Clone());
    }
  }
  return visible;
}

std::optional<NotchAnswerQueue::NotificationTarget>
NotchAnswerQueue::SelectNotificationTarget(
    const std::optional<NotificationTarget>& previous) const {
  if (previous) {
    const auto* item = FindItem(inbox_, previous->id);
    const auto* correlation = item ? item->FindString("correlationId") : nullptr;
    if (correlation && *correlation == previous->correlation &&
        IsNotificationPending(*item)) {
      return previous;
    }
  }
  for (const auto& entry : inbox_) {
    const auto* item = entry.GetIfDict();
    if (!item || !IsNotificationPending(*item)) {
      continue;
    }
    const auto* id = item->FindString("id");
    const auto* correlation = item->FindString("correlationId");
    if (id && !id->empty() && correlation && !correlation->empty()) {
      return NotificationTarget{*id, *correlation};
    }
  }
  return std::nullopt;
}

bool NotchAnswerQueue::Enqueue(const base::DictValue& gesture) {
  return Enqueue(gesture, /*from_system_notification=*/false);
}

bool NotchAnswerQueue::EnqueueNotificationOpen(
    const base::DictValue& gesture) {
  return Enqueue(gesture, /*from_system_notification=*/true);
}

bool NotchAnswerQueue::Enqueue(const base::DictValue& gesture,
                               bool from_system_notification) {
  const auto* id = gesture.FindString("id");
  const auto* kind = gesture.FindString("kind");
  const auto* expected = gesture.FindString("correlationId");
  const auto* attempt = gesture.FindString("attempt");
  if (gesture.size() != 4u || !id || !kind || !expected || !attempt ||
      !base::Uuid::ParseLowercase(*attempt).is_valid() ||
      committed_opens_.contains(*attempt) ||
      (*kind != "open" && *kind != "dismiss") || deliveries_.contains(*id) ||
      std::ranges::count_if(deliveries_, [](const auto& entry) {
        return entry.second.phase != Phase::kSettled;
      }) >= kMaxOutstandingAnswers) {
    return false;
  }
  const auto* item = FindItem(inbox_, *id);
  const auto* correlation = item ? item->FindString("correlationId") : nullptr;
  if (!correlation || correlation->empty() || *correlation != *expected ||
      (from_system_notification &&
       (*kind != "open" || !IsNotificationPending(*item)))) {
    return false;
  }
  auto answer = base::DictValue()
                    .Set("id", *id)
                    .Set("correlationId", *correlation)
                    .Set("kind", *kind)
                    .Set("attempt", *attempt);
  deliveries_.emplace(
      *id, Delivery{*correlation, *attempt, Phase::kQueued, *kind != "open",
                    from_system_notification});
  pending_.push_back(std::move(answer));
  return true;
}

base::ListValue NotchAnswerQueue::Drain() {
  base::ListValue batch;
  while (!pending_.empty()) {
    auto& answer = pending_.front();
    deliveries_.find(*answer.FindString("id"))->second.phase = Phase::kDrained;
    batch.Append(std::move(answer));
    pending_.pop_front();
  }
  return batch;
}

std::optional<std::string> NotchAnswerQueue::CommitOpen(
    std::string_view id,
    std::string_view attempt,
    bool system_notifications_enabled) {
  const auto delivery = deliveries_.find(id);
  if (delivery == deliveries_.end() || delivery->second.attempt != attempt ||
      delivery->second.phase != Phase::kDrained || delivery->second.terminal ||
      delivery->second.opening) {
    return std::nullopt;
  }
  const auto* item = FindItem(inbox_, id);
  const auto* correlation = item ? item->FindString("correlationId") : nullptr;
  if (!correlation || *correlation != delivery->second.correlation ||
      (delivery->second.from_system_notification &&
       (!system_notifications_enabled || !IsNotificationPending(*item)))) {
    return std::nullopt;
  }
  if (!committed_opens_.insert(std::string(attempt)).second) {
    return std::nullopt;
  }
  delivery->second.opening = true;
  committed_order_.emplace_back(attempt);
  if (committed_order_.size() > kRecentCommittedOpens) {
    committed_opens_.erase(committed_order_.front());
    committed_order_.pop_front();
  }
  return delivery->second.from_system_notification ? std::string(id)
                                                   : *correlation;
}

bool NotchAnswerQueue::Settle(std::string_view id,
                              std::string_view attempt,
                              bool ok) {
  auto delivery = deliveries_.find(id);
  if (delivery == deliveries_.end() || delivery->second.attempt != attempt ||
      delivery->second.phase != Phase::kDrained) {
    return false;
  }
  const auto* item = FindItem(inbox_, id);
  const auto* correlation = item ? item->FindString("correlationId") : nullptr;
  if (ok && delivery->second.terminal && correlation &&
      *correlation == delivery->second.correlation) {
    delivery->second.phase = Phase::kSettled;
  } else {
    deliveries_.erase(delivery);
  }
  return true;
}

NotchAnswerQueue::Expiry NotchAnswerQueue::Expire(std::string_view id,
                                                  std::string_view attempt) {
  auto delivery = deliveries_.find(id);
  if (delivery == deliveries_.end() || delivery->second.attempt != attempt ||
      delivery->second.phase == Phase::kSettled) {
    return Expiry::kNone;
  }
  std::erase_if(pending_, [&](const base::DictValue& answer) {
    return *answer.FindString("id") == id &&
           *answer.FindString("attempt") == attempt;
  });
  const auto outcome = delivery->second.opening ? Expiry::kOpenUnconfirmed
                                                : Expiry::kUndelivered;
  deliveries_.erase(delivery);
  return outcome;
}

std::vector<NotchAnswerQueue::UnconfirmedOpen>
NotchAnswerQueue::RetireDocument() {
  std::vector<UnconfirmedOpen> unconfirmed;
  for (const auto& [item, delivery] : deliveries_) {
    if (delivery.opening) {
      unconfirmed.push_back({item, delivery.attempt});
    }
  }
  inbox_.clear();
  pending_.clear();
  deliveries_.clear();
  return unconfirmed;
}

void NotchAnswerQueue::Clear() {
  RetireDocument();
  committed_opens_.clear();
  committed_order_.clear();
}

}  // namespace magican::helpers
