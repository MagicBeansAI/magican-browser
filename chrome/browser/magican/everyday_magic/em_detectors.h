// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_DETECTORS_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_DETECTORS_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/time/time.h"

namespace magican::em {

inline constexpr size_t kMinSelectionScalars = 12;
inline constexpr size_t kMaxSelectionScalars = 1500;
inline constexpr size_t kMaxExcerptScalars = 4000;
inline constexpr size_t kMaxTitleScalars = 300;
inline constexpr base::TimeDelta kDwellThreshold = base::Seconds(40);
inline constexpr base::TimeDelta kDwellRepeat = base::Minutes(10);
inline constexpr base::TimeDelta kRecentInput = base::Seconds(60);
inline constexpr base::TimeDelta kSelectRepeat = base::Seconds(60);
inline constexpr base::TimeDelta kFinishStable = base::Seconds(1);
inline constexpr int kFinishGrowPx = 200;

// A selection the browser already attributed to fresh primary-frame input
// outside an editable control. `editable` refuses the text. Empty when the
// text must not be sent.
std::optional<std::string> ConsiderSelect(std::string_view text,
                                          bool editable,
                                          base::TimeTicks now,
                                          base::TimeTicks* last_same,
                                          std::string* last_prefix);

class DwellDetector {
 public:
  DwellDetector() = default;

  // Adds `elapsed` only while the page is visible and the owner was active
  // within kRecentInput. Fires once per sanitized URL per kDwellRepeat.
  // Crossing 40s inside that window zeroes the accumulator and does not
  // fire again for that same URL. A different URL has its own window.
  // An empty URL clears the accumulator and does not count.
  bool Tick(bool visible,
            bool recent_input,
            base::TimeDelta elapsed,
            std::string_view sanitized_url,
            base::TimeTicks now);
  void Reset();

 private:
  base::TimeDelta visible_;
  std::string url_;
  std::string sent_url_;
  base::TimeTicks last_sent_;
  bool has_sent_ = false;
};

enum class FinishSignal {
  kNone,
  kWait,
  kFire,
  kCancel,
};

struct FinishSample {
  int scroll_y = 0;
  int doc_h = 0;
  int view_h = 0;
  bool user_scroll = false;
  bool article = false;
  // A real input since this document's navigation. Scroll restoration and
  // a synthetic scroll do not set this.
  bool gesture_since_navigation = false;
};

// One real, user-driven near-end crossing of a recognized article, after
// the document height stays put for kFinishStable. The user scroll starts
// the wait. A later sample confirms it without a second scroll. Leaving
// the end, or growth of more than kFinishGrowPx, cancels the wait (an
// infinite scroller grows). Fires once until Reset.
class FinishDetector {
 public:
  FinishSignal Consider(const FinishSample& sample, base::TimeTicks now);
  void Reset();

 private:
  bool fired_ = false;
  bool pending_ = false;
  int pending_doc_h_ = 0;
  base::TimeTicks pending_at_;
};

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_DETECTORS_H_
