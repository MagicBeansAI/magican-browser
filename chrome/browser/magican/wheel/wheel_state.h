// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STATE_H_
#define CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STATE_H_

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/magican/automation/tab_key.h"

namespace magican::wheel {

// One authority per tab (design-language.html, "Driver chip"). kPeer is
// another device or person driving the tab through the engine; the run's
// peer origin (contract v1 §4.5) names it, and its hue is kDriverPeer coral.
enum class WheelDriver { kYou, kMagican, kNeedsYou, kPeer };

enum class PeerTakeoverState {
  kNone,
  kPending,
  kUncertain,
  kRefused,
  kDisconnected,
  kStale,
};

// The hue a surface shows during a handoff (design-language.html, "Wheel
// who · control · premium"): the running handover's incoming driver once
// its raw progress passes halfway, else the hue the surface showed before
// it. Raw progress on purpose — an eased threshold would flip a surface at
// a different instant than the knob.
inline WheelDriver ShownHandoverHue(double raw_progress, WheelDriver incoming,
                                    WheelDriver pre_handoff) {
  return raw_progress >= 0.5 ? incoming : pre_handoff;
}

// Shared disjoint-color wipe extent for the chip and strip. `progress` is
// already eased with the common 350 ms handoff curve. Endpoints snap cleanly.
inline int WheelHandoffWipeWidth(int width, double progress) {
  return static_cast<int>(std::max(0, width) * std::clamp(progress, 0.0, 1.0));
}

// Complementary clips in local coordinates. Keeping the outgoing paint out of
// the incoming span matters when a compact glyph has transparent pixels.
struct WheelHandoffWipeRegions {
  float incoming_x;
  float incoming_width;
  float outgoing_x;
  float outgoing_width;
};

inline WheelHandoffWipeRegions WheelHandoffRegions(float width, double progress,
                                                   bool rtl) {
  const float whole = std::max(0.0f, width);
  const float incoming = static_cast<float>(whole * std::clamp(progress, 0.0, 1.0));
  const float outgoing = whole - incoming;
  return rtl ? WheelHandoffWipeRegions{outgoing, incoming, 0.0f, outgoing}
             : WheelHandoffWipeRegions{0.0f, incoming, incoming, outgoing};
}

// The purpose a Magican tab row names instead of its driver
// (tabs-two-kinds.html, "Which tab is whose"): a Teach stage tab or a
// Thread's reference tab. Do and Loose tabs have none.
enum class TabPurposeLabel { kTeach, kThread };

struct WheelSnapshot {
  std::optional<WheelDriver> driver;
  uint64_t revision = 0;
  // Presentation-only. An outstanding request leaves the current driver and
  // the pinned control revision unchanged until the engine acknowledges it.
  bool resume_pending = false;
  // True only while this tab's admitted lesson execution owns the lesson
  // scope. The presentation calls the agent Tutor in that context.
  bool tutor = false;
  // The peer's name when driver is kPeer (the run's peer origin). Empty for
  // every other driver. The chip paints the name in place of the static Peer
  // label so the owner sees who drives, not an icon alone.
  std::string peer_name;
  bool peer_release_available = false;
  PeerTakeoverState peer_takeover_state = PeerTakeoverState::kNone;

  bool operator==(const WheelSnapshot&) const = default;
};

using WheelChanged = base::RepeatingCallback<void(WheelSnapshot)>;

// P4-wheel-core is the sole publisher. All calls and callbacks are on the UI
// sequence. WatchWheel supplies the initial snapshot before returning, then
// ordered updates. The revision increases for the same tab even across a clear
// (driver == nullopt) and subsequent acquisition.
class WheelStateProvider {
 public:
  virtual ~WheelStateProvider() = default;
  virtual base::CallbackListSubscription WatchWheel(automation::TabKey tab,
                                                    WheelChanged callback) = 0;
};

// Core installs the provider while running and clears it before destruction.
void SetWheelStateProvider(WheelStateProvider* provider);

// The strip stays hidden until Core has installed a provider.
bool HasWheelStateProvider();

bool IsWheelUiEnabled();

// Reads through the provider's synchronous initial snapshot. Native action
// dispatch uses this even when a previously observed snapshot is available.
WheelSnapshot ReadWheelState(automation::TabKey tab);

// Subscribes through provider installation/removal and the shared phase gate.
// Keep the observation scoped to one UI consumer.
class WheelStateObservation {
 public:
  WheelStateObservation(automation::TabKey tab, WheelChanged callback);
  ~WheelStateObservation();

  WheelStateObservation(const WheelStateObservation&) = delete;
  WheelStateObservation& operator=(const WheelStateObservation&) = delete;

 private:
  void Connect();

  const automation::TabKey tab_;
  WheelChanged callback_;
  base::CallbackListSubscription provider_changed_;
  base::CallbackListSubscription watched_tab_;
  base::WeakPtrFactory<WheelStateObservation> weak_factory_{this};
};

}  // namespace magican::wheel

#endif  // CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STATE_H_
