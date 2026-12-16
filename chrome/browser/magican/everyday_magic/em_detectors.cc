// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_detectors.h"

#include <utility>

#include "base/strings/string_number_conversions.h"
#include "chrome/browser/magican/everyday_magic/em_text.h"
#include "crypto/hash.h"

namespace magican::em {
namespace {

bool NearEnd(const FinishSample& sample) {
  if (sample.view_h <= 0 || sample.doc_h <= 0) {
    return false;
  }
  if (sample.doc_h <= sample.view_h * 2) {
    return false;
  }
  return sample.scroll_y + sample.view_h >= sample.doc_h - 40;
}

}  // namespace

std::optional<std::string> ConsiderSelect(std::string_view text,
                                          bool editable,
                                          base::TimeTicks now,
                                          base::TimeTicks* last_same,
                                          std::string* last_digest) {
  if (editable || !last_same || !last_digest) {
    return std::nullopt;
  }
  std::optional<std::string> cleaned =
      CleanClip(text, kMaxSelectionScalars, CleanBreaks::kSpace);
  if (!cleaned) {
    return std::nullopt;
  }
  const std::optional<size_t> count = ScalarCount(*cleaned);
  if (!count || *count < kMinSelectionScalars) {
    Wipe(&*cleaned);
    return std::nullopt;
  }
  // Compare the complete normalized payload. Retain no raw text for
  // cooldown and reuse the same digest for the upload proof.
  std::string digest = base::HexEncodeLower(crypto::hash::Sha256(*cleaned));
  if (digest == *last_digest && !last_same->is_null() &&
      now - *last_same < kSelectRepeat) {
    Wipe(&*cleaned);
    Wipe(&digest);
    return std::nullopt;
  }
  Wipe(last_digest);
  *last_digest = std::move(digest);
  *last_same = now;
  return cleaned;
}

bool DwellDetector::Tick(bool visible,
                         bool recent_input,
                         base::TimeDelta elapsed,
                         std::string_view sanitized_url,
                         base::TimeTicks now,
                         bool commit) {
  if (sanitized_url.empty()) {
    url_.clear();
    visible_ = base::TimeDelta();
    return false;
  }
  if (sanitized_url != url_) {
    url_ = std::string(sanitized_url);
    visible_ = base::TimeDelta();
  }
  if (visible && recent_input && elapsed.is_positive()) {
    visible_ += elapsed;
  }
  if (visible_ < kDwellThreshold) {
    return false;
  }
  if (has_sent_ && sent_url_ == sanitized_url &&
      now - last_sent_ < kDwellRepeat) {
    visible_ = base::TimeDelta();
    return false;
  }
  if (!commit) {
    return true;
  }
  visible_ = base::TimeDelta();
  has_sent_ = true;
  last_sent_ = now;
  sent_url_ = std::string(sanitized_url);
  return true;
}

void DwellDetector::Reset() {
  visible_ = base::TimeDelta();
  Wipe(&url_);
  Wipe(&sent_url_);
  last_sent_ = base::TimeTicks();
  has_sent_ = false;
}

void DwellClock::Break() {
  counting_ = false;
}

base::TimeDelta DwellClock::Advance(bool admitted, base::TimeTicks now) {
  base::TimeDelta credited;
  if (counting_ && admitted && !last_.is_null() && now > last_) {
    credited = now - last_;
    if (credited > kDwellTickCap) {
      credited = kDwellTickCap;
    }
  }
  last_ = now;
  counting_ = admitted;
  return credited;
}

FinishSignal FinishDetector::Consider(const FinishSample& sample,
                                      base::TimeTicks now,
                                      bool commit) {
  if (fired_) {
    return FinishSignal::kNone;
  }
  const bool eligible = sample.article && sample.gesture_since_navigation &&
                        sample.user_scroll && NearEnd(sample);
  if (pending_) {
    // A zero-sized sample is a gap in observation, not a shorter page.
    if (sample.doc_h <= 0 || sample.view_h <= 0) {
      return FinishSignal::kWait;
    }
    if (sample.doc_h > pending_doc_h_ + kFinishGrowPx) {
      pending_ = false;
      return FinishSignal::kCancel;
    }
    // The crossing was already a user scroll. Confirming it only needs the
    // article to stay near the end, so a later sample may have user_scroll
    // false. Leaving the end cancels it.
    const bool still = sample.article && sample.gesture_since_navigation &&
                       NearEnd(sample);
    if (!still) {
      pending_ = false;
      return FinishSignal::kCancel;
    }
    if (now - pending_at_ >= kFinishStable) {
      if (!commit) {
        return FinishSignal::kFire;
      }
      pending_ = false;
      fired_ = true;
      return FinishSignal::kFire;
    }
    return FinishSignal::kWait;
  }
  if (!eligible) {
    return FinishSignal::kNone;
  }
  pending_ = true;
  pending_doc_h_ = sample.doc_h;
  pending_at_ = now;
  return FinishSignal::kWait;
}

void FinishDetector::Reset() {
  fired_ = false;
  pending_ = false;
  pending_doc_h_ = 0;
  pending_at_ = base::TimeTicks();
}

uint64_t AmbientGate::TryReserve(base::TimeTicks now) {
  if (flight_ != 0 && now < flight_until_) {
    return 0;
  }
  flight_ = 0;
  flight_until_ = base::TimeTicks();
  flight_reserved_at_ = base::TimeTicks();
  if (!reserved_at_.is_null() && now - reserved_at_ < kAmbientGap) {
    return 0;
  }
  ++next_flight_;
  if (next_flight_ == 0) {
    ++next_flight_;
  }
  flight_ = next_flight_;
  reserved_at_ = now;
  flight_reserved_at_ = now;
  flight_until_ = now + kAmbientGap;
  return flight_;
}

bool AmbientGate::Owns(uint64_t flight) const {
  return flight != 0 && flight == flight_;
}

void AmbientGate::HoldForUpload(uint64_t flight) {
  if (!Owns(flight)) {
    return;
  }
  flight_until_ = base::TimeTicks::Max();
}

void AmbientGate::NoteSent(uint64_t flight, base::TimeTicks now) {
  if (!Owns(flight)) {
    return;
  }
  flight_ = 0;
  flight_until_ = base::TimeTicks();
  flight_reserved_at_ = base::TimeTicks();
  if (reserved_at_.is_null() || now > reserved_at_) {
    reserved_at_ = now;
  }
}

void AmbientGate::NoteAttempt(base::TimeTicks now) {
  if (reserved_at_.is_null() || now > reserved_at_) {
    reserved_at_ = now;
  }
}

base::TimeTicks AmbientGate::UploadReadyAt(uint64_t flight) const {
  if (!Owns(flight) || flight_reserved_at_.is_null() ||
      reserved_at_ <= flight_reserved_at_) {
    return base::TimeTicks();
  }
  return reserved_at_ + kAmbientGap;
}

AmbientAction AmbientGate::NextAction(uint64_t flight,
                                      bool retried,
                                      base::TimeTicks now,
                                      base::TimeTicks* ready) const {
  if (ready) {
    *ready = base::TimeTicks();
  }
  // A missing id is not a retry. A retry keeps the id it was reserved with
  // even after NoteSent cleared ownership.
  if (flight == 0 || (!Owns(flight) && !retried)) {
    return AmbientAction::kDrop;
  }
  if (Owns(flight)) {
    const base::TimeTicks at = UploadReadyAt(flight);
    if (!at.is_null() && now < at) {
      if (ready) {
        *ready = at;
      }
      return AmbientAction::kWait;
    }
    return AmbientAction::kSend;
  }
  return AmbientAction::kRetry;
}

void AmbientGate::Release(uint64_t flight) {
  if (!Owns(flight)) {
    return;
  }
  flight_ = 0;
  flight_until_ = base::TimeTicks();
  flight_reserved_at_ = base::TimeTicks();
}

}  // namespace magican::em
