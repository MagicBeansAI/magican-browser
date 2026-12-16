// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_PROJECTION_STATE_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_PROJECTION_STATE_H_

#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

namespace magican::live_automation {

// One instance per consumer and authority lifetime. Facts must be bounded,
// consumer-approved values. Revisions are local and convey no permission.
template <typename Facts>
class ProjectionState {
 public:
  enum class Change { kSame, kChanged, kLost, kExhausted };

  const std::optional<Facts>& facts() const { return facts_; }
  uint64_t revision() const { return revision_; }
  bool Current(uint64_t revision) const {
    return facts_.has_value() && revision == revision_;
  }

  // Call immediately on coverage loss or observed replacement. A later
  // identical value must not validate work started before the gap.
  void Invalidate() { facts_.reset(); }

  Change Update(std::optional<Facts> next) {
    if (next == facts_) {
      return Change::kSame;
    }
    if (!next) {
      Invalidate();
      return Change::kLost;
    }
    if (revision_ == std::numeric_limits<uint64_t>::max()) {
      Invalidate();
      return Change::kExhausted;
    }
    facts_ = std::move(next);
    ++revision_;
    return Change::kChanged;
  }

 private:
  std::optional<Facts> facts_;
  uint64_t revision_ = 0;
};

}  // namespace magican::live_automation

#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_PROJECTION_STATE_H_
