// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/orb_session.h"

#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::shell {
namespace {

NotchAreas MacNotchAreas() {
  NotchAreas areas;
  areas.top_inset_points = 32;
  areas.screen_width_points = 1512;
  areas.left_visible_width_points = 681;
  areas.right_visible_width_points = 681;
  return areas;
}

class ScriptedNotchOrb : public NotchOrbAcquisition {
 public:
  bool accept_next = false;

  bool Acquire(const OrbSurfacePresentation& presentation) override {
    ++acquire_count_;
    last_ = presentation;
    if (!accept_next) {
      return false;
    }
    accept_next = false;
    return true;
  }

  void Release() override { ++release_count_; }

  int acquire_count() const { return acquire_count_; }
  const OrbSurfacePresentation& last() const { return last_; }

 private:
  int acquire_count_ = 0;
  int release_count_ = 0;
  OrbSurfacePresentation last_;
};

class FixedNotch : public NotchGeometrySource {
 public:
  int reads = 0;
  bool ready = true;

  bool Read(NotchAreas* areas) override {
    ++reads;
    if (!ready) {
      return false;
    }
    *areas = MacNotchAreas();
    return true;
  }
};

class FakeTutorEngine : public DrawTutorEngine {
 public:
  bool allow = true;
  std::vector<TutorRun> runs;

  bool Start(std::string_view, std::string*) override { return false; }
  bool Submit(const ClassifiedResume&) override { return false; }
  bool Active(std::vector<TutorRun>* out) override {
    if (!allow) {
      return false;
    }
    *out = runs;
    return true;
  }
  bool Stop(size_t*) override { return false; }
};

OrbHotkeyHint Hint(std::string keys, std::string action) {
  OrbHotkeyHint hint;
  hint.keys = std::move(keys);
  hint.action = std::move(action);
  return hint;
}

TEST(OrbSessionTest, NotchPredicateMatchesTheHundredFiftyPointEar) {
  const NotchMetrics notched = NotchFromVisibleTopAreas(MacNotchAreas());
  EXPECT_TRUE(notched.has_notch);
  EXPECT_DOUBLE_EQ(150.0, notched.notch_width_points);
  EXPECT_DOUBLE_EQ(32.0, notched.top_inset_points);

  NotchAreas notchless;
  notchless.screen_width_points = 1512;
  const NotchMetrics none = NotchFromVisibleTopAreas(notchless);
  EXPECT_FALSE(none.has_notch);
  EXPECT_DOUBLE_EQ(0.0, none.notch_width_points);
  EXPECT_DOUBLE_EQ(0.0, none.top_inset_points);

  NotchAreas barely = MacNotchAreas();
  barely.top_inset_points = 0.5;
  EXPECT_FALSE(NotchFromVisibleTopAreas(barely).has_notch);

  NotchAreas hair = MacNotchAreas();
  hair.screen_width_points = 100;
  hair.left_visible_width_points = 38;
  hair.right_visible_width_points = 38;
  EXPECT_FALSE(NotchFromVisibleTopAreas(hair).has_notch);

  NotchAreas broken = MacNotchAreas();
  broken.top_inset_points = std::numeric_limits<double>::quiet_NaN();
  EXPECT_FALSE(NotchFromVisibleTopAreas(broken).has_notch);
}

TEST(OrbSessionTest, BuiltInScreenWinsAndAnEmptyListHasNoNotch) {
  EXPECT_FALSE(NotchFromScreens({}).has_notch);

  ScreenNotchSample external;
  external.name = "LG UltraFine";
  external.areas = MacNotchAreas();
  ScreenNotchSample built_in;
  built_in.name = "Built-in Retina Display";
  const NotchMetrics prefers_built_in =
      NotchFromScreens({external, built_in});
  EXPECT_FALSE(prefers_built_in.has_notch);
  EXPECT_DOUBLE_EQ(0.0, prefers_built_in.notch_width_points);

  ScreenNotchSample plain;
  plain.name = "Studio Display";
  plain.areas = MacNotchAreas();
  ScreenNotchSample later;
  later.name = "Other";
  later.areas = MacNotchAreas();
  later.areas.top_inset_points = 40;
  later.areas.screen_width_points = 1000;
  later.areas.left_visible_width_points = 400;
  later.areas.right_visible_width_points = 400;
  const NotchMetrics first = NotchFromScreens({plain, later});
  EXPECT_TRUE(first.has_notch);
  EXPECT_DOUBLE_EQ(150.0, first.notch_width_points);
}

TEST(OrbSessionTest, HiddenOrbDoesNotAskAndTheSnapshotIsOff) {
  StubNotchOrbAcquisition window;
  AbsentNotchGeometry geometry;
  OrbSession session(&window, &geometry);

  const OrbSurfacePresentation presentation = session.GetPresentation();
  EXPECT_EQ(OrbMode::kHidden, presentation.mode);
  EXPECT_EQ(std::string_view("hidden"), OrbModeName(presentation.mode));
  EXPECT_FALSE(presentation.visible);
  EXPECT_TRUE(presentation.docked);
  EXPECT_FALSE(presentation.notch);
  EXPECT_DOUBLE_EQ(0.0, presentation.notch_width_points);
  EXPECT_DOUBLE_EQ(0.0, presentation.notch_height_points);
  EXPECT_TRUE(presentation.voice_visible);
  EXPECT_FALSE(presentation.voice_drawer_open);
  EXPECT_FALSE(presentation.inbox_open);
  EXPECT_EQ(0u, presentation.attention_count);
  EXPECT_FALSE(presentation.runs_panel_open);
  EXPECT_TRUE(presentation.runs_panel_run.empty());
  EXPECT_EQ(0u, presentation.duration_ms);
  EXPECT_EQ(0u, presentation.revision);
  EXPECT_EQ(std::string(kNotchOrbLabel), presentation.label);
  EXPECT_FALSE(presentation.reset_home);
  EXPECT_FALSE(presentation.resting.has_value());
  EXPECT_FALSE(presentation.expanded.has_value());
  EXPECT_FALSE(presentation.dock_y.has_value());
  EXPECT_EQ(0, window.acquire_count());
  EXPECT_FALSE(session.GetIntro().visible);
  EXPECT_TRUE(session.GetIntro().hints.empty());

  const OrbVoiceSnapshot snapshot = session.GetSnapshot();
  EXPECT_EQ("off", snapshot.state);
  EXPECT_EQ("Resting", snapshot.status);
  EXPECT_TRUE(snapshot.phase.empty());
  EXPECT_FALSE(snapshot.window_open);
  EXPECT_EQ(0u, snapshot.revision);
}

TEST(OrbSessionTest, SpotlightAsksAndTheStubDeclines) {
  StubNotchOrbAcquisition window;
  AbsentNotchGeometry geometry;
  OrbSession session(&window, &geometry);
  session.SetReducedMotion(true);
  session.Collapse();
  session.SetReducedMotion(false);
  session.ToggleVoiceDrawer();
  EXPECT_TRUE(session.GetPresentation().voice_drawer_open);

  session.Expand();
  EXPECT_EQ(OrbMode::kSpotlight, session.GetPresentation().mode);
  EXPECT_EQ(std::string_view("spotlight"),
            OrbModeName(OrbMode::kSpotlight));
  EXPECT_FALSE(session.GetPresentation().docked);
  EXPECT_TRUE(session.GetPresentation().visible);
  EXPECT_TRUE(session.GetPresentation().voice_visible);
  EXPECT_FALSE(session.GetPresentation().voice_drawer_open);
  EXPECT_FALSE(session.drawer_hold_closed());
  EXPECT_FALSE(session.drawer_manual());
  EXPECT_EQ(0u, session.GetPresentation().duration_ms);
  EXPECT_EQ(kOrbWakeHoldMs, window.last().duration_ms);
  EXPECT_EQ(std::string(kNotchOrbLabel), window.last().label);
  EXPECT_TRUE(window.last().visible);
  EXPECT_FALSE(window.last().docked);
  EXPECT_TRUE(session.window_wanted());
  EXPECT_FALSE(session.window_acquired());

  const uint64_t revision = session.revision();
  const int asks = window.acquire_count();
  session.Spotlight();
  EXPECT_EQ(OrbMode::kSpotlight, session.GetPresentation().mode);
  EXPECT_GT(session.revision(), revision);
  EXPECT_EQ(asks + 1, window.acquire_count());
  EXPECT_EQ(0, window.release_count());
}

TEST(OrbSessionTest, ReducedMotionPresentsWithNoDuration) {
  StubNotchOrbAcquisition window;
  AbsentNotchGeometry geometry;
  OrbSession session(&window, &geometry);
  session.SetReducedMotion(true);
  session.Expand();
  EXPECT_EQ(0u, window.last().duration_ms);
  EXPECT_EQ(OrbMode::kSpotlight, window.last().mode);
  session.Collapse();
  EXPECT_EQ(OrbMode::kResting, session.GetPresentation().mode);
  EXPECT_EQ(0u, window.last().duration_ms);
  EXPECT_TRUE(session.GetPresentation().docked);

  session.SetReducedMotion(false);
  session.Collapse();
  EXPECT_EQ(OrbMode::kSettling, session.GetPresentation().mode);
  session.SetReducedMotion(true);
  session.CompleteMotion(session.revision());
  EXPECT_EQ(OrbMode::kResting, session.GetPresentation().mode);
  EXPECT_EQ(0u, window.last().duration_ms);
}

TEST(OrbSessionTest, InstalledAreasShowAPhysicalNotch) {
  StubNotchOrbAcquisition window;
  AbsentNotchGeometry geometry;
  OrbSession session(&window, &geometry);
  session.SetNotchAreas(MacNotchAreas());
  EXPECT_EQ(0, window.acquire_count());
  EXPECT_TRUE(session.GetPresentation().notch);
  EXPECT_DOUBLE_EQ(150.0, session.GetPresentation().notch_width_points);
  EXPECT_DOUBLE_EQ(32.0, session.GetPresentation().notch_height_points);
  EXPECT_FALSE(session.GetPresentation().visible);

  session.Expand();
  EXPECT_TRUE(window.last().notch);
  EXPECT_DOUBLE_EQ(150.0, window.last().notch_width_points);
  EXPECT_DOUBLE_EQ(32.0, window.last().notch_height_points);
  EXPECT_EQ(kOrbWakeHoldMs, window.last().duration_ms);
}

TEST(OrbSessionTest, AFailedScreenReadIsTriedAgain) {
  StubNotchOrbAcquisition window;
  FixedNotch geometry;
  geometry.ready = false;
  OrbSession session(&window, &geometry);
  EXPECT_FALSE(session.GetPresentation().notch);
  EXPECT_EQ(1, geometry.reads);
  geometry.ready = true;
  EXPECT_TRUE(session.GetPresentation().notch);
  EXPECT_DOUBLE_EQ(150.0, session.GetPresentation().notch_width_points);
  EXPECT_EQ(2, geometry.reads);
  session.GetPresentation();
  EXPECT_EQ(2, geometry.reads);
  EXPECT_EQ(0, window.acquire_count());

  session.Expand();
  EXPECT_TRUE(window.last().notch);
  EXPECT_DOUBLE_EQ(150.0, window.last().notch_width_points);
  EXPECT_EQ(1, window.acquire_count());

  StubNotchOrbAcquisition late_window;
  FixedNotch late;
  late.ready = false;
  OrbSession late_session(&late_window, &late);
  late_session.Expand();
  EXPECT_FALSE(late_window.last().notch);
  EXPECT_EQ(1, late_window.acquire_count());
  late.ready = true;
  EXPECT_TRUE(late_session.GetPresentation().notch);
  EXPECT_TRUE(late_window.last().notch);
  EXPECT_DOUBLE_EQ(150.0, late_window.last().notch_width_points);
  EXPECT_EQ(2, late_window.acquire_count());
  EXPECT_EQ(0u, late_window.last().duration_ms);
  EXPECT_EQ(OrbMode::kSpotlight, late_session.GetPresentation().mode);
  EXPECT_EQ(2, late_window.acquire_count());

  NotchAreas none;
  session.SetNotchAreas(none);
  EXPECT_FALSE(session.GetPresentation().notch);
  EXPECT_FALSE(window.last().notch);
  EXPECT_EQ(2, geometry.reads);
  EXPECT_EQ(0u, window.last().duration_ms);
}

TEST(OrbSessionTest, AbsentGeometryStaysNotchless) {
  StubNotchOrbAcquisition window;
  AbsentNotchGeometry geometry;
  OrbSession session(&window, &geometry);
  session.Expand();
  EXPECT_FALSE(window.last().notch);
  EXPECT_DOUBLE_EQ(0.0, window.last().notch_width_points);
  EXPECT_DOUBLE_EQ(0.0, window.last().notch_height_points);
}

TEST(OrbSessionTest, CollapseSettlesAndAStaleGenerationDoesNotLand) {
  StubNotchOrbAcquisition window;
  AbsentNotchGeometry geometry;
  OrbSession session(&window, &geometry);
  session.Expand();
  session.Collapse();
  EXPECT_EQ(OrbMode::kSettling, session.GetPresentation().mode);
  EXPECT_EQ(std::string_view("settling"), OrbModeName(OrbMode::kSettling));
  EXPECT_TRUE(session.GetPresentation().docked);
  EXPECT_EQ(0u, session.GetPresentation().duration_ms);
  EXPECT_EQ(kOrbSettleMs, window.last().duration_ms);
  EXPECT_EQ(2, window.acquire_count());

  const uint64_t settling = session.revision();
  session.CompleteMotion(settling - 1);
  EXPECT_EQ(OrbMode::kSettling, session.GetPresentation().mode);
  session.ToggleVoiceDrawer();
  EXPECT_FALSE(session.GetPresentation().voice_drawer_open);
  EXPECT_EQ(OrbMode::kSettling, session.GetPresentation().mode);
  session.CompleteMotion(settling);
  EXPECT_EQ(OrbMode::kResting, session.GetPresentation().mode);
  EXPECT_EQ(std::string_view("resting"), OrbModeName(OrbMode::kResting));
  EXPECT_EQ(kOrbPresentMs, window.last().duration_ms);
  EXPECT_EQ(0u, session.GetPresentation().duration_ms);
  session.CompleteMotion(settling);
  EXPECT_EQ(OrbMode::kResting, session.GetPresentation().mode);
}

TEST(OrbSessionTest, ResetHomeForgetsASpotAndEdgeStaysOnTheRestingEar) {
  StubNotchOrbAcquisition window;
  AbsentNotchGeometry geometry;
  OrbSession session(&window, &geometry);

  OrbHome hidden;
  hidden.dock_y = 0.4;
  EXPECT_TRUE(session.RememberHome(hidden));
  EXPECT_EQ(0, window.acquire_count());
  EXPECT_FALSE(session.window_wanted());

  session.SetReducedMotion(true);
  session.Collapse();
  session.SetReducedMotion(false);
  EXPECT_FALSE(window.last().reset_home);
  EXPECT_DOUBLE_EQ(0.4, *window.last().dock_y);

  const int showed = window.acquire_count();
  OrbHome home;
  home.resting = OrbPlacement{-1.0, 2.0};
  home.expanded = OrbPlacement{0.25, 0.5};
  home.dock_y = 1.5;
  EXPECT_TRUE(session.RememberHome(home));
  EXPECT_DOUBLE_EQ(0.0, session.home().resting->x);
  EXPECT_DOUBLE_EQ(1.0, session.home().resting->y);
  EXPECT_DOUBLE_EQ(1.0, *session.home().dock_y);
  EXPECT_EQ(showed + 1, window.acquire_count());
  EXPECT_FALSE(window.last().reset_home);
  EXPECT_EQ(0u, window.last().duration_ms);
  EXPECT_DOUBLE_EQ(0.0, window.last().resting->x);
  EXPECT_DOUBLE_EQ(1.0, window.last().resting->y);
  EXPECT_DOUBLE_EQ(0.25, window.last().expanded->x);
  EXPECT_DOUBLE_EQ(0.5, window.last().expanded->y);
  EXPECT_DOUBLE_EQ(1.0, *window.last().dock_y);

  const int placed = window.acquire_count();
  OrbHome bad = session.home();
  bad.dock_y = std::numeric_limits<double>::quiet_NaN();
  EXPECT_FALSE(session.RememberHome(bad));
  EXPECT_TRUE(session.home().resting.has_value());
  EXPECT_TRUE(session.home().dock_y.has_value());
  EXPECT_EQ(placed, window.acquire_count());
  EXPECT_DOUBLE_EQ(1.0, *window.last().dock_y);

  const uint64_t before_edge = session.revision();
  session.SetEdgeOpen(true);
  EXPECT_FALSE(session.edge_open());
  EXPECT_EQ(before_edge, session.revision());

  session.Collapse();
  EXPECT_FALSE(window.last().reset_home);
  EXPECT_DOUBLE_EQ(1.0, *window.last().dock_y);
  EXPECT_TRUE(window.last().resting.has_value());

  session.ResetHome();
  EXPECT_FALSE(session.home().resting.has_value());
  EXPECT_FALSE(session.home().expanded.has_value());
  EXPECT_FALSE(session.home().dock_y.has_value());
  EXPECT_FALSE(session.edge_open());
  EXPECT_TRUE(window.last().reset_home);
  EXPECT_FALSE(window.last().resting.has_value());
  EXPECT_FALSE(window.last().expanded.has_value());
  EXPECT_FALSE(window.last().dock_y.has_value());
  const int reset_asks = window.acquire_count();
  EXPECT_TRUE(session.GetPresentation().reset_home);
  EXPECT_EQ(reset_asks, window.acquire_count());
  EXPECT_EQ(OrbMode::kSettling, session.GetPresentation().mode);

  session.CompleteMotion(session.revision());
  EXPECT_TRUE(window.last().reset_home);
  EXPECT_FALSE(window.last().dock_y.has_value());
  EXPECT_EQ(OrbMode::kResting, session.GetPresentation().mode);
  const uint64_t resting = session.revision();
  session.SetEdgeOpen(true);
  EXPECT_TRUE(session.edge_open());
  EXPECT_GT(session.revision(), resting);
  EXPECT_EQ(kOrbEdgeSlideMs, window.last().duration_ms);
  const uint64_t opened = session.revision();
  session.SetEdgeOpen(true);
  EXPECT_EQ(opened, session.revision());

  session.Expand();
  session.SetEdgeOpen(false);
  EXPECT_TRUE(session.edge_open());
  EXPECT_EQ(OrbMode::kSpotlight, session.GetPresentation().mode);

  StubNotchOrbAcquisition locked_window;
  FixedNotch locked_geometry;
  OrbSession locked(&locked_window, &locked_geometry);
  locked.SetReducedMotion(true);
  OrbHome spot;
  spot.dock_y = 0.2;
  EXPECT_TRUE(locked.RememberHome(spot));
  EXPECT_EQ(0, locked_window.acquire_count());
  locked.Collapse();
  EXPECT_EQ(1, locked_geometry.reads);
  EXPECT_FALSE(locked_window.last().reset_home);
  EXPECT_DOUBLE_EQ(0.2, *locked_window.last().dock_y);
  locked.ResetHome();
  EXPECT_TRUE(locked_window.last().reset_home);
  EXPECT_FALSE(locked_window.last().dock_y.has_value());
  const int locked_asks = locked_window.acquire_count();
  EXPECT_TRUE(locked.GetPresentation().reset_home);
  EXPECT_EQ(locked_asks, locked_window.acquire_count());
  EXPECT_EQ(1, locked_geometry.reads);
}

TEST(OrbSessionTest, ADeclinedResetStaysUntilTheWindowAcceptsIt) {
  ScriptedNotchOrb window;
  FixedNotch geometry;
  geometry.ready = false;
  OrbSession session(&window, &geometry);
  session.SetReducedMotion(true);
  OrbHome home;
  home.dock_y = 0.3;
  EXPECT_TRUE(session.RememberHome(home));
  EXPECT_EQ(0, window.acquire_count());

  session.Collapse();
  EXPECT_FALSE(window.last().reset_home);
  EXPECT_DOUBLE_EQ(0.3, *window.last().dock_y);

  session.ResetHome();
  EXPECT_TRUE(window.last().reset_home);
  EXPECT_FALSE(window.last().dock_y.has_value());
  EXPECT_FALSE(session.window_acquired());
  const int declined = window.acquire_count();
  const int reads = geometry.reads;

  geometry.ready = true;
  window.accept_next = true;
  EXPECT_FALSE(session.GetPresentation().reset_home);
  EXPECT_TRUE(window.last().reset_home);
  EXPECT_FALSE(window.last().dock_y.has_value());
  EXPECT_TRUE(session.window_acquired());
  EXPECT_EQ(declined + 1, window.acquire_count());
  EXPECT_EQ(reads + 1, geometry.reads);
  EXPECT_EQ(0u, window.last().duration_ms);

  EXPECT_FALSE(session.GetPresentation().reset_home);
  EXPECT_EQ(declined + 1, window.acquire_count());
  EXPECT_EQ(reads + 1, geometry.reads);
}

TEST(OrbSessionTest, VoiceDrawerOpensFromHiddenAndStaysShutInSpotlight) {
  StubNotchOrbAcquisition window;
  AbsentNotchGeometry geometry;
  OrbSession session(&window, &geometry);
  session.ToggleVoiceDrawer();
  EXPECT_EQ(OrbMode::kResting, session.GetPresentation().mode);
  EXPECT_TRUE(session.GetPresentation().voice_drawer_open);
  EXPECT_FALSE(session.drawer_hold_closed());
  EXPECT_TRUE(session.drawer_manual());
  EXPECT_EQ(1u, session.idle_generation());
  EXPECT_EQ(1, window.acquire_count());
  EXPECT_EQ(kOrbPresentMs, window.last().duration_ms);
  EXPECT_EQ(0u, session.GetPresentation().duration_ms);

  const uint64_t resting = session.revision();
  session.ToggleVoiceDrawer();
  EXPECT_FALSE(session.GetPresentation().voice_drawer_open);
  EXPECT_TRUE(session.drawer_hold_closed());
  EXPECT_FALSE(session.drawer_manual());
  EXPECT_EQ(resting, session.revision());
  EXPECT_EQ(2u, session.idle_generation());
  EXPECT_EQ(0u, window.last().duration_ms);

  session.Expand();
  const uint64_t spotlight = session.revision();
  const int asks = window.acquire_count();
  const uint64_t idle = session.idle_generation();
  session.ToggleVoiceDrawer();
  EXPECT_FALSE(session.GetPresentation().voice_drawer_open);
  EXPECT_EQ(spotlight, session.revision());
  EXPECT_EQ(asks, window.acquire_count());
  EXPECT_EQ(idle, session.idle_generation());
}

TEST(OrbSessionTest, IntroPlaysOnceAndAStaleFinishDoesNotSettle) {
  StubNotchOrbAcquisition quiet;
  AbsentNotchGeometry quiet_geometry;
  OrbSession skipped(&quiet, &quiet_geometry);
  EXPECT_EQ(0u, skipped.PlayIntro({}));
  EXPECT_EQ(0, quiet.acquire_count());
  EXPECT_EQ(0u, skipped.PlayIntro({Hint("Hold Left Option", "Talk")}));
  EXPECT_EQ(0, quiet.acquire_count());

  StubNotchOrbAcquisition blanks;
  AbsentNotchGeometry blank_geometry;
  OrbSession blank(&blanks, &blank_geometry);
  EXPECT_EQ(0u, blank.PlayIntro({Hint("  ", "Talk")}));
  EXPECT_EQ(0, blanks.acquire_count());

  StubNotchOrbAcquisition long_window;
  AbsentNotchGeometry long_geometry;
  OrbSession only_long(&long_window, &long_geometry);
  OrbHotkeyHint too_long = Hint(std::string(241, 'a'), "Talk");
  EXPECT_EQ(0u, only_long.PlayIntro({too_long}));
  EXPECT_EQ(0u, only_long.PlayIntro({Hint("Hold Left Option", "Talk")}));
  EXPECT_EQ(0, long_window.acquire_count());

  StubNotchOrbAcquisition sized_window;
  AbsentNotchGeometry sized_geometry;
  OrbSession sized(&sized_window, &sized_geometry);
  std::vector<OrbHotkeyHint> sized_hints;
  sized_hints.push_back(too_long);
  sized_hints.push_back(Hint(std::string(240, 'b'), "Show"));
  EXPECT_NE(0u, sized.PlayIntro(std::move(sized_hints)));
  ASSERT_EQ(static_cast<size_t>(1), sized.GetIntro().hints.size());
  EXPECT_EQ(std::string(240, 'b'), sized.GetIntro().hints[0].keys);
  EXPECT_EQ(3200u, kOrbIntroHoldMs);

  StubNotchOrbAcquisition window;
  AbsentNotchGeometry geometry;
  OrbSession session(&window, &geometry);
  std::vector<OrbHotkeyHint> many;
  for (int i = 0; i < 9; ++i) {
    many.push_back(Hint("  Hold Left Option  ", " Talk "));
  }
  const uint64_t generation = session.PlayIntro(std::move(many));
  EXPECT_EQ(1u, generation);
  EXPECT_TRUE(session.GetIntro().visible);
  EXPECT_EQ(static_cast<size_t>(8), session.GetIntro().hints.size());
  EXPECT_EQ("Hold Left Option", session.GetIntro().hints[0].keys);
  EXPECT_EQ("Talk", session.GetIntro().hints[0].action);
  EXPECT_TRUE(session.edge_open());
  EXPECT_EQ(OrbMode::kResting, session.GetPresentation().mode);
  EXPECT_EQ(kOrbPresentMs, window.last().duration_ms);
  EXPECT_EQ(1, window.acquire_count());

  const uint64_t revision = session.revision();
  session.SetEdgeOpen(false);
  EXPECT_TRUE(session.edge_open());
  EXPECT_EQ(revision, session.revision());
  session.FinishIntro(generation + 1);
  EXPECT_TRUE(session.GetIntro().visible);
  session.FinishIntro(0);
  EXPECT_TRUE(session.GetIntro().visible);
  session.Expand();
  EXPECT_TRUE(session.GetIntro().visible);
  EXPECT_EQ(OrbMode::kSpotlight, session.GetPresentation().mode);
  session.FinishIntro(generation);
  EXPECT_FALSE(session.GetIntro().visible);
  EXPECT_FALSE(session.edge_open());
  EXPECT_EQ(OrbMode::kSettling, session.GetPresentation().mode);
  EXPECT_EQ(0u, session.PlayIntro({Hint("Hold Left Option", "Talk")}));
}

TEST(OrbSessionTest, TutorHandoffReadsTheDrawSessionAndDoesNotAsk) {
  StubNotchOrbAcquisition window;
  AbsentNotchGeometry geometry;
  OrbSession session(&window, &geometry);
  EXPECT_FALSE(session.TutorHandoff().answered);

  StubDrawOverlayAcquisition draw_window;
  DecliningDrawTutorEngine declining;
  DrawTutorSession declined(&draw_window, &declining);
  session.SetTutorSession(&declined);
  EXPECT_FALSE(session.TutorHandoff().answered);
  EXPECT_EQ(0, draw_window.acquire_count());
  EXPECT_EQ(0, window.acquire_count());

  FakeTutorEngine engine;
  TutorRun run;
  run.id = "tutor-1";
  run.title = "Limits";
  engine.runs.push_back(run);
  DrawTutorSession live(&draw_window, &engine);
  session.SetTutorSession(&live);
  const OrbTutorHandoff handoff = session.TutorHandoff();
  EXPECT_TRUE(handoff.answered);
  ASSERT_EQ(1u, handoff.runs.size());
  EXPECT_EQ("tutor-1", handoff.runs[0].id);
  EXPECT_EQ(0, window.acquire_count());
  EXPECT_EQ(0, draw_window.acquire_count());

  engine.runs.clear();
  const OrbTutorHandoff empty = session.TutorHandoff();
  EXPECT_TRUE(empty.answered);
  EXPECT_TRUE(empty.runs.empty());
  engine.allow = false;
  EXPECT_FALSE(session.TutorHandoff().answered);
  session.SetTutorSession(nullptr);
}

TEST(OrbSessionTest, AttentionStaysAClosedSeam) {
  StubNotchOrbAcquisition window;
  AbsentNotchGeometry geometry;
  OrbSession session(&window, &geometry);
  OrbAttention attention;
  attention.inbox_open = true;
  attention.attention_count = 3;
  session.SetAttention(attention);
  EXPECT_EQ(0, window.acquire_count());
  EXPECT_TRUE(session.GetPresentation().inbox_open);
  EXPECT_EQ(3u, session.GetPresentation().attention_count);
  EXPECT_FALSE(session.GetPresentation().runs_panel_open);
  EXPECT_TRUE(session.GetPresentation().runs_panel_run.empty());
  EXPECT_EQ(OrbMode::kHidden, session.GetPresentation().mode);

  session.Expand();
  EXPECT_FALSE(session.GetPresentation().docked);
  EXPECT_FALSE(session.GetPresentation().inbox_open);
  EXPECT_EQ(3u, window.last().attention_count);
  EXPECT_FALSE(window.last().voice_drawer_open);
  EXPECT_FALSE(window.last().runs_panel_open);
  const int asks = window.acquire_count();
  attention.inbox_open = true;
  attention.attention_count = 4;
  session.SetAttention(attention);
  EXPECT_EQ(asks + 1, window.acquire_count());
  EXPECT_EQ(4u, window.last().attention_count);
  EXPECT_TRUE(window.last().inbox_open);
  EXPECT_FALSE(window.last().voice_drawer_open);
  EXPECT_EQ(0u, window.last().duration_ms);
  EXPECT_EQ(OrbMode::kSpotlight, window.last().mode);
}

TEST(OrbSessionTest, VoiceDrawerAndInboxDoNotStayOpenTogether) {
  StubNotchOrbAcquisition window;
  AbsentNotchGeometry geometry;
  OrbSession session(&window, &geometry);

  OrbAttention attention;
  attention.inbox_open = true;
  attention.attention_count = 3;
  session.SetAttention(attention);
  EXPECT_EQ(0, window.acquire_count());
  EXPECT_TRUE(session.GetPresentation().inbox_open);
  EXPECT_EQ(3u, session.GetPresentation().attention_count);

  session.ToggleVoiceDrawer();
  EXPECT_TRUE(session.GetPresentation().voice_drawer_open);
  EXPECT_FALSE(session.GetPresentation().inbox_open);
  EXPECT_EQ(3u, session.GetPresentation().attention_count);
  EXPECT_TRUE(window.last().voice_drawer_open);
  EXPECT_FALSE(window.last().inbox_open);
  EXPECT_EQ(OrbMode::kResting, window.last().mode);

  session.SetAttention(attention);
  EXPECT_FALSE(session.GetPresentation().voice_drawer_open);
  EXPECT_FALSE(session.drawer_hold_closed());
  EXPECT_FALSE(session.drawer_manual());
  EXPECT_TRUE(session.GetPresentation().inbox_open);
  EXPECT_EQ(3u, window.last().attention_count);
  EXPECT_FALSE(window.last().voice_drawer_open);
  EXPECT_EQ(0u, window.last().duration_ms);

  session.ToggleVoiceDrawer();
  EXPECT_TRUE(session.drawer_manual());
  attention.inbox_open = false;
  attention.attention_count = 5;
  session.SetAttention(attention);
  EXPECT_TRUE(session.GetPresentation().voice_drawer_open);
  EXPECT_TRUE(session.drawer_manual());
  EXPECT_FALSE(session.GetPresentation().inbox_open);
  EXPECT_EQ(5u, window.last().attention_count);

  session.Collapse();
  EXPECT_FALSE(window.last().voice_drawer_open);
  EXPECT_FALSE(session.drawer_hold_closed());
  EXPECT_FALSE(session.drawer_manual());
  EXPECT_FALSE(window.last().inbox_open);
  EXPECT_EQ(5u, window.last().attention_count);
  EXPECT_EQ(OrbMode::kSettling, window.last().mode);
  session.CompleteMotion(session.revision());
  EXPECT_EQ(OrbMode::kResting, session.GetPresentation().mode);

  attention.inbox_open = true;
  session.SetAttention(attention);
  EXPECT_TRUE(window.last().inbox_open);
  EXPECT_FALSE(window.last().voice_drawer_open);
  session.Expand();
  EXPECT_FALSE(session.GetPresentation().inbox_open);
  EXPECT_FALSE(window.last().inbox_open);
  EXPECT_FALSE(session.GetPresentation().voice_drawer_open);
  EXPECT_EQ(5u, window.last().attention_count);
  EXPECT_EQ(OrbMode::kSpotlight, window.last().mode);

  attention.inbox_open = true;
  session.SetAttention(attention);
  EXPECT_TRUE(window.last().inbox_open);
  session.Collapse();
  EXPECT_FALSE(session.GetPresentation().inbox_open);
  EXPECT_FALSE(window.last().inbox_open);
  EXPECT_FALSE(session.GetPresentation().voice_drawer_open);
  EXPECT_EQ(5u, window.last().attention_count);
  EXPECT_EQ(OrbMode::kSettling, window.last().mode);
}

TEST(OrbSessionTest, DestroyReleasesOnlyAfterAShow) {
  StubNotchOrbAcquisition quiet;
  {
    AbsentNotchGeometry geometry;
    OrbSession session(&quiet, &geometry);
  }
  EXPECT_EQ(0, quiet.acquire_count());
  EXPECT_EQ(0, quiet.release_count());

  StubNotchOrbAcquisition window;
  {
    AbsentNotchGeometry geometry;
    OrbSession session(&window, &geometry);
    session.Expand();
    session.Spotlight();
    EXPECT_EQ(2, window.acquire_count());
    EXPECT_EQ(0, window.release_count());
  }
  EXPECT_EQ(1, window.release_count());
}

TEST(OrbSessionTest, VoiceSnapshotDoesNotAcquire) {
  StubNotchOrbAcquisition window;
  AbsentNotchGeometry geometry;
  OrbSession session(&window, &geometry);
  OrbVoiceSnapshot snapshot;
  snapshot.revision = 4;
  snapshot.state = "armed";
  snapshot.phase = "armed";
  snapshot.status = "Ready when you are";
  snapshot.window_open = true;
  session.SetVoiceSnapshot(snapshot);
  EXPECT_EQ(0, window.acquire_count());
  EXPECT_EQ(OrbMode::kHidden, session.GetPresentation().mode);
  EXPECT_EQ("armed", session.GetSnapshot().state);
  EXPECT_EQ("armed", session.GetSnapshot().phase);
  EXPECT_TRUE(session.GetSnapshot().window_open);
}

}  // namespace
}  // namespace magican::shell
