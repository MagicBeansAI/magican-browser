// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_FRAME_RAIL_HOVER_DWELL_H_
#define CHROME_BROWSER_UI_VIEWS_FRAME_RAIL_HOVER_DWELL_H_

#include <cstdlib>

#include "base/time/time.h"

namespace magican {

// The native vertical-tab dwell rule, shared by both leading rails.
class RailHoverDwell {
 public:
  static constexpr auto kSampleInterval = base::Milliseconds(10);

  bool started() const { return !start_.is_null(); }
  void Reset() { start_ = base::TimeTicks(); }

  bool Sample(int x, bool near_inside_edge, base::TimeTicks now) {
    if (!started()) {
      start_ = now;
      start_x_ = x;
      samples_ = 1;
      return false;
    }
    ++samples_;
    const auto elapsed = now - start_;
    if (elapsed <= base::Milliseconds(50) ||
        (near_inside_edge && elapsed <= base::Milliseconds(200))) {
      return false;
    }
    return samples_ >= 3 && static_cast<double>(std::abs(x - start_x_)) /
                                    elapsed.InMilliseconds() <
                                0.25;
  }

 private:
  base::TimeTicks start_;
  int start_x_ = 0;
  int samples_ = 0;
};

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_FRAME_RAIL_HOVER_DWELL_H_
