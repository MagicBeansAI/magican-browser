// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/orb_session.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/strings/string_util.h"

namespace magican::shell {

namespace {

constexpr size_t kMaxHints = 8;
constexpr size_t kMaxHintBytes = 240;

uint64_t SaturatingAdd(uint64_t value) {
  if (value == std::numeric_limits<uint64_t>::max()) {
    return value;
  }
  return value + 1;
}

std::string Trimmed(std::string_view text) {
  return std::string(base::TrimWhitespaceASCII(text, base::TRIM_ALL));
}

bool NamesBuiltIn(std::string_view name) {
  const std::string lower = base::ToLowerASCII(std::string(name));
  return lower.find("built-in") != std::string::npos;
}

bool CleanSpot(const std::optional<OrbPlacement>& spot,
               std::optional<OrbPlacement>* cleaned) {
  if (!spot) {
    cleaned->reset();
    return true;
  }
  if (!std::isfinite(spot->x) || !std::isfinite(spot->y)) {
    return false;
  }
  OrbPlacement value;
  value.x = std::clamp(spot->x, 0.0, 1.0);
  value.y = std::clamp(spot->y, 0.0, 1.0);
  *cleaned = value;
  return true;
}

bool CleanDock(const std::optional<double>& dock,
               std::optional<double>* cleaned) {
  if (!dock) {
    cleaned->reset();
    return true;
  }
  if (!std::isfinite(*dock)) {
    return false;
  }
  *cleaned = std::clamp(*dock, 0.0, 1.0);
  return true;
}

}  // namespace

std::string_view OrbModeName(OrbMode mode) {
  switch (mode) {
    case OrbMode::kHidden:
      return "hidden";
    case OrbMode::kResting:
      return "resting";
    case OrbMode::kSpotlight:
      return "spotlight";
    case OrbMode::kSettling:
      return "settling";
  }
  return "hidden";
}

NotchMetrics NotchFromVisibleTopAreas(const NotchAreas& areas) {
  NotchMetrics none;
  if (!std::isfinite(areas.top_inset_points) ||
      !std::isfinite(areas.screen_width_points) ||
      !std::isfinite(areas.left_visible_width_points) ||
      !std::isfinite(areas.right_visible_width_points)) {
    return none;
  }
  double obscured = areas.screen_width_points;
  obscured -= areas.left_visible_width_points;
  obscured -= areas.right_visible_width_points;
  if (obscured < 0.0) {
    obscured = 0.0;
  }
  const bool has_notch = areas.top_inset_points > 0.5 &&
                         areas.left_visible_width_points > 0.0 &&
                         areas.right_visible_width_points > 0.0 &&
                         obscured > 24.0 &&
                         obscured < areas.screen_width_points;
  if (!has_notch) {
    return none;
  }
  none.top_inset_points = areas.top_inset_points;
  none.notch_width_points = obscured;
  none.has_notch = true;
  return none;
}

NotchMetrics NotchFromScreens(const std::vector<ScreenNotchSample>& screens) {
  std::optional<NotchMetrics> fallback;
  for (const ScreenNotchSample& screen : screens) {
    const NotchMetrics metrics = NotchFromVisibleTopAreas(screen.areas);
    if (NamesBuiltIn(screen.name)) {
      return metrics;
    }
    if (!fallback && metrics.has_notch) {
      fallback = metrics;
    }
  }
  if (!fallback) {
    return NotchMetrics();
  }
  return *fallback;
}

NotchGeometrySource::~NotchGeometrySource() = default;

AbsentNotchGeometry::AbsentNotchGeometry() = default;
AbsentNotchGeometry::~AbsentNotchGeometry() = default;

bool AbsentNotchGeometry::Read(NotchAreas*) {
  return false;
}

NotchOrbAcquisition::~NotchOrbAcquisition() = default;

StubNotchOrbAcquisition::StubNotchOrbAcquisition() = default;
StubNotchOrbAcquisition::~StubNotchOrbAcquisition() = default;

bool StubNotchOrbAcquisition::Acquire(const OrbSurfacePresentation&
                                      presentation) {
  ++acquire_count_;
  last_ = presentation;
  return false;
}

void StubNotchOrbAcquisition::Release() {
  ++release_count_;
}

OrbSession::OrbSession(NotchOrbAcquisition* acquisition,
                       NotchGeometrySource* geometry)
    : acquisition_(acquisition),
      geometry_(geometry),
      tutor_(nullptr) {
  CHECK(acquisition_);
  CHECK(geometry_);
  voice_.state = "off";
  voice_.status = "Resting";
}

OrbSession::~OrbSession() {
  // A session that asked for the notch window still releases it.
  if (!window_wanted_) {
    return;
  }
  window_wanted_ = false;
  window_acquired_ = false;
  acquisition_->Release();
}

void OrbSession::SetTutorSession(DrawTutorSession* session) {
  tutor_ = session;
}

OrbIntro OrbSession::GetIntro() const {
  OrbIntro intro;
  intro.visible = intro_open_;
  intro.hints = intro_hints_;
  return intro;
}

OrbVoiceSnapshot OrbSession::GetSnapshot() const {
  return voice_;
}

void OrbSession::SetVoiceSnapshot(OrbVoiceSnapshot snapshot) {
  voice_ = std::move(snapshot);
}

OrbSurfacePresentation OrbSession::GetPresentation() {
  // A screen that was not ready at show time still reaches the window.
  if (EnsureGeometry() && window_wanted_) {
    window_acquired_ = acquisition_->Acquire(Current());
  }
  return Current();
}

void OrbSession::Expand() {
  EnterSpotlight();
}

void OrbSession::Spotlight() {
  EnterSpotlight();
}

void OrbSession::ResetHome() {
  home_ = OrbHome();
  reset_home_ = true;
  Settle();
  reset_home_ = false;
}

void OrbSession::SetEdgeOpen(bool open) {
  if (intro_open_ || mode_ != OrbMode::kResting || home_.resting ||
      edge_open_ == open) {
    return;
  }
  edge_open_ = open;
  Bump();
  Present(reduced_motion_ ? 0 : kOrbEdgeSlideMs);
}

void OrbSession::Collapse() {
  Settle();
}

void OrbSession::SetReducedMotion(bool reduced) {
  reduced_motion_ = reduced;
}

void OrbSession::ToggleVoiceDrawer() {
  if (mode_ == OrbMode::kSpotlight || mode_ == OrbMode::kSettling) {
    return;
  }
  const bool open = !voice_drawer_open_;
  voice_drawer_open_ = open;
  voice_drawer_hold_closed_ = !open;
  voice_drawer_manual_ = open;
  idle_generation_ = SaturatingAdd(idle_generation_);
  if (open) {
    CloseInbox();
  }
  if (mode_ == OrbMode::kHidden && open) {
    intro_open_ = false;
    edge_open_ = false;
    mode_ = OrbMode::kResting;
    Bump();
    Present(reduced_motion_ ? 0 : kOrbPresentMs);
    return;
  }
  if (mode_ == OrbMode::kResting) {
    Present(0);
  }
}

uint64_t OrbSession::PlayIntro(std::vector<OrbHotkeyHint> hints) {
  if (intro_played_) {
    return 0;
  }
  intro_played_ = true;
  std::vector<OrbHotkeyHint> kept;
  for (OrbHotkeyHint& hint : hints) {
    hint.keys = Trimmed(hint.keys);
    hint.action = Trimmed(hint.action);
    if (hint.keys.empty() || hint.action.empty()) {
      continue;
    }
    if (hint.keys.size() > kMaxHintBytes ||
        hint.action.size() > kMaxHintBytes) {
      continue;
    }
    kept.push_back(std::move(hint));
    if (kept.size() == kMaxHints) {
      break;
    }
  }
  if (kept.empty()) {
    return 0;
  }
  intro_hints_ = std::move(kept);
  intro_generation_ = SaturatingAdd(intro_generation_);
  intro_open_ = true;
  edge_open_ = true;
  mode_ = OrbMode::kResting;
  Bump();
  Present(reduced_motion_ ? 0 : kOrbPresentMs);
  return intro_generation_;
}

void OrbSession::FinishIntro(uint64_t generation) {
  if (!intro_open_ || generation == 0 || generation != intro_generation_) {
    return;
  }
  Settle();
}

void OrbSession::CompleteMotion(uint64_t generation) {
  if (generation == 0 || generation != revision_ ||
      mode_ != OrbMode::kSettling) {
    return;
  }
  mode_ = OrbMode::kResting;
  Bump();
  Present(reduced_motion_ ? 0 : kOrbPresentMs);
}

void OrbSession::SetNotchAreas(NotchAreas areas) {
  metrics_ = NotchFromVisibleTopAreas(areas);
  geometry_locked_ = true;
  if (!window_wanted_) {
    return;
  }
  window_acquired_ = acquisition_->Acquire(Current());
}

bool OrbSession::RememberHome(OrbHome home) {
  OrbHome cleaned;
  if (!CleanSpot(home.resting, &cleaned.resting) ||
      !CleanSpot(home.expanded, &cleaned.expanded) ||
      !CleanDock(home.dock_y, &cleaned.dock_y)) {
    return false;
  }
  home_ = cleaned;
  if (!window_wanted_) {
    return true;
  }
  window_acquired_ = acquisition_->Acquire(Current());
  return true;
}

void OrbSession::SetAttention(OrbAttention attention) {
  attention_ = attention;
  if (attention_.inbox_open) {
    CloseDrawer();
  }
  if (!window_wanted_) {
    return;
  }
  window_acquired_ = acquisition_->Acquire(Current());
}

OrbTutorHandoff OrbSession::TutorHandoff() {
  OrbTutorHandoff handoff;
  if (!tutor_) {
    return handoff;
  }
  std::vector<TutorRun> runs;
  if (tutor_->TutorActive(&runs) != DrawTutorResult::kOk) {
    return handoff;
  }
  handoff.answered = true;
  handoff.runs = std::move(runs);
  return handoff;
}

void OrbSession::CloseDrawer() {
  voice_drawer_open_ = false;
  voice_drawer_hold_closed_ = false;
  voice_drawer_manual_ = false;
}

void OrbSession::CloseInbox() {
  attention_.inbox_open = false;
}

void OrbSession::EnterSpotlight() {
  voice_visible_ = true;
  CloseDrawer();
  CloseInbox();
  mode_ = OrbMode::kSpotlight;
  Bump();
  Present(reduced_motion_ ? 0 : kOrbWakeHoldMs);
}

void OrbSession::Settle() {
  // Reset Home and a finished intro share this path, so both drop
  // the side panel with Collapse.
  intro_open_ = false;
  edge_open_ = false;
  CloseDrawer();
  CloseInbox();
  if (reduced_motion_) {
    mode_ = OrbMode::kResting;
    Bump();
    Present(0);
    return;
  }
  mode_ = OrbMode::kSettling;
  Bump();
  Present(kOrbSettleMs);
}

void OrbSession::Present(uint64_t duration_ms) {
  EnsureGeometry();
  if (mode_ == OrbMode::kHidden) {
    return;
  }
  window_wanted_ = true;
  OrbSurfacePresentation presentation = Current();
  presentation.duration_ms = duration_ms;
  window_acquired_ = acquisition_->Acquire(presentation);
}

bool OrbSession::EnsureGeometry() {
  if (geometry_locked_) {
    return false;
  }
  NotchAreas areas;
  if (!geometry_->Read(&areas)) {
    return false;
  }
  metrics_ = NotchFromVisibleTopAreas(areas);
  geometry_locked_ = true;
  return true;
}

OrbSurfacePresentation OrbSession::Current() const {
  OrbSurfacePresentation presentation;
  presentation.label = kNotchOrbLabel;
  presentation.mode = mode_;
  presentation.notch = metrics_.has_notch;
  // Spotlight is the center Orb. Every other mode stays on the bezel.
  // A saved spot does not undock the ear.
  presentation.docked = mode_ != OrbMode::kSpotlight;
  presentation.notch_width_points = metrics_.notch_width_points;
  presentation.notch_height_points = metrics_.top_inset_points;
  presentation.revision = revision_;
  presentation.inbox_open = attention_.inbox_open;
  presentation.attention_count = attention_.attention_count;
  presentation.voice_visible = voice_visible_;
  presentation.voice_drawer_open = voice_drawer_open_;
  presentation.runs_panel_open = false;
  presentation.runs_panel_run.clear();
  presentation.visible = mode_ != OrbMode::kHidden;
  presentation.resting = home_.resting;
  presentation.expanded = home_.expanded;
  presentation.dock_y = home_.dock_y;
  presentation.reset_home = reset_home_;
  return presentation;
}

void OrbSession::Bump() {
  revision_ = SaturatingAdd(revision_);
}

}  // namespace magican::shell
