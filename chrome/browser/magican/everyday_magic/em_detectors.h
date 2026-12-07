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
inline constexpr size_t kMaxTitleScalars = 300;
inline constexpr base::TimeDelta kDwellThreshold = base::Seconds(40);
inline constexpr base::TimeDelta kDwellRepeat = base::Minutes(10);
// One tick credits at most this long. A longer gap is a stalled timer,
// not a visit.
inline constexpr base::TimeDelta kDwellTickCap = base::Seconds(2);
inline constexpr base::TimeDelta kRecentInput = base::Seconds(60);
inline constexpr base::TimeDelta kSelectRepeat = base::Seconds(60);
inline constexpr base::TimeDelta kFinishStable = base::Seconds(1);
inline constexpr int kFinishGrowPx = 200;
// The engine refuses a non-explicit moment until 4s after the one it
// admitted. Enqueue precedes that admission by the loopback trip, so the
// browser quiet period is one second longer. Select does not use it.
inline constexpr base::TimeDelta kAmbientGap = base::Seconds(5);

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
  // within kRecentInput. With `commit`, fires once per sanitized URL per
  // kDwellRepeat and records that send. A false `commit` still accumulates
  // and still applies the repeat window. It returns true when a send is
  // due, and the accumulator stays so a later commit can record it.
  // Crossing 40s inside the repeat window zeroes the accumulator and does
  // not fire again for that same URL. A different URL has its own window.
  // An empty URL clears the accumulator and does not count.
  bool Tick(bool visible,
            bool recent_input,
            base::TimeDelta elapsed,
            std::string_view sanitized_url,
            base::TimeTicks now,
            bool commit = true);
  void Reset();

 private:
  base::TimeDelta visible_;
  std::string url_;
  std::string sent_url_;
  base::TimeTicks last_sent_;
  bool has_sent_ = false;
};

// Credits a tick gap only when the previous tick was admitted, this tick
// is admitted, and Break did not run between them. Break is how a hide or
// capture turning off drops that gap. The cap is kDwellTickCap. This does
// not clear the detector's accumulated time.
class DwellClock {
 public:
  void Break();
  base::TimeDelta Advance(bool admitted, base::TimeTicks now);

 private:
  bool counting_ = false;
  base::TimeTicks last_;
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
// infinite scroller grows). Fires once until Reset. A false `commit`
// returns kFire and leaves the pending wait, so a later sample can still
// cancel it.
class FinishDetector {
 public:
  FinishSignal Consider(const FinishSample& sample,
                        base::TimeTicks now,
                        bool commit = true);
  void Reset();

 private:
  bool fired_ = false;
  bool pending_ = false;
  int pending_doc_h_ = 0;
  base::TimeTicks pending_at_;
};

// What Pump does with one queued ambient body. The body's own flight id
// is the argument. kDrop loses a reservation that is not a retry. kWait
// holds an owned flight whose clock was moved by a later attempt. kSend
// stamps that owned flight and uploads. kRetry uploads a body that already
// started once, and NoteAttempt moves the clock without dropping whoever
// is owned now.
enum class AmbientAction {
  kDrop,
  kWait,
  kSend,
  kRetry,
};

// Profile-wide quiet period between dwell and article_done. TryReserve
// claims the next kAmbientGap and returns a flight id. Zero refuses.
// HoldForUpload keeps that id until the upload starts, so a body waiting
// behind another request does not open the next window. NoteSent moves the
// claim to the upload start and drops only that id. NoteAttempt moves the
// claim forward for a retry and leaves the owned id in place. A body the
// gate no longer owns is dropped unless that body already started an
// upload. Release ends the flight and leaves the quiet period in place.
class AmbientGate {
 public:
  uint64_t TryReserve(base::TimeTicks now);
  bool Owns(uint64_t flight) const;
  void HoldForUpload(uint64_t flight);
  void NoteSent(uint64_t flight, base::TimeTicks now);
  void NoteAttempt(base::TimeTicks now);
  // Null when `flight` is not owned, or it is owned and the clock has not
  // moved past its reserve time. A non-null time is when that owned flight
  // may start.
  base::TimeTicks UploadReadyAt(uint64_t flight) const;
  AmbientAction NextAction(uint64_t flight,
                           bool retried,
                           base::TimeTicks now,
                           base::TimeTicks* ready) const;
  void Release(uint64_t flight);

 private:
  uint64_t next_flight_ = 0;
  uint64_t flight_ = 0;
  base::TimeTicks reserved_at_;
  // reserved_at_ at the moment `flight_` was reserved. A later NoteAttempt
  // or NoteSent can move reserved_at_ past this without taking the id.
  base::TimeTicks flight_reserved_at_;
  base::TimeTicks flight_until_;
};

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_DETECTORS_H_
