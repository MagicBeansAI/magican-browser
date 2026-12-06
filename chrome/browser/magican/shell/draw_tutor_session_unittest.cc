// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/draw_tutor_session.h"

#include <string>
#include <vector>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::shell {
namespace {

class FakeEngine : public DrawTutorEngine {
 public:
  bool allow = true;
  std::string next_id = "exec-1";
  std::string last_prompt;
  ClassifiedResume last_resume;
  int starts = 0;
  int submits = 0;
  size_t stopped = 2;
  std::vector<TutorRun> runs;

  bool Start(std::string_view prompt, std::string* execution_id) override {
    ++starts;
    last_prompt = std::string(prompt);
    if (!allow) {
      return false;
    }
    *execution_id = next_id;
    return true;
  }

  bool Submit(const ClassifiedResume& resume) override {
    ++submits;
    last_resume = resume;
    return allow;
  }

  bool Active(std::vector<TutorRun>* out) override {
    if (!allow) {
      return false;
    }
    *out = runs;
    return true;
  }

  bool Stop(size_t* out) override {
    if (!allow) {
      return false;
    }
    *out = stopped;
    return true;
  }
};

TutorStatus Working(std::string detail) {
  TutorStatus status;
  status.status = " working ";
  status.session_id = " tutor-1 ";
  status.canvas_mode = "blackboard";
  status.rail = "tutor";
  status.detail = std::move(detail);
  return status;
}

base::DictValue Shape(const char* space) {
  base::DictValue shape;
  shape.Set("type", "stroke");
  if (space) {
    shape.Set("coordinate_space", space);
  }
  return shape;
}

HudScope OtherThread() {
  HudScope scope;
  scope.thread_id = "other-thread";
  return scope;
}

TEST(DrawTutorSessionTest, WorkingAsksOnceAndTheStubDeclines) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);
  EXPECT_FALSE(session.TakeTutorStatus().has_value());

  ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(Working("line")));
  EXPECT_FALSE(session.window_acquired());
  EXPECT_TRUE(session.window_wanted());
  EXPECT_EQ(1, window.acquire_count());
  EXPECT_EQ(0, window.release_count());
  EXPECT_TRUE(window.last().visible);
  EXPECT_TRUE(window.last().blackboard);
  EXPECT_EQ("working", window.last().status);
  EXPECT_EQ("tutor-1", window.last().session_id);
  EXPECT_EQ("tutor", window.last().rail);
  EXPECT_EQ("line", window.last().detail);

  const std::optional<TutorStatus> status = session.TakeTutorStatus();
  ASSERT_TRUE(status.has_value());
  EXPECT_EQ("working", status->status);
  EXPECT_EQ("working", session.TakeTutorStatus()->status);
}

TEST(DrawTutorSessionTest, IdleDoesNotAskUntilWorking) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);
  TutorStatus idle;
  idle.status = "";
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(idle));
  EXPECT_EQ(0, window.acquire_count());
  EXPECT_FALSE(session.window_wanted());
  EXPECT_EQ("idle", session.TakeTutorStatus()->status);

  ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(Working("line")));
  TutorStatus later;
  later.status = "idle";
  later.canvas_mode = "screen_overlay";
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(later));
  EXPECT_EQ(2, window.acquire_count());
  EXPECT_EQ(0, window.release_count());
  EXPECT_EQ("idle", window.last().status);
  EXPECT_EQ("screen_overlay", window.last().canvas_mode);
  EXPECT_FALSE(window.last().blackboard);
  EXPECT_TRUE(session.window_wanted());
}

TEST(DrawTutorSessionTest, BadStatusLeavesThePreviousOne) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(Working("line")));
  const int acquires = window.acquire_count();

  TutorStatus bad = Working("nope");
  bad.status = "busy";
  EXPECT_EQ(DrawTutorResult::kRefused, session.ShowTutorStatus(bad));
  bad = Working("nope");
  bad.canvas_mode = "screen";
  EXPECT_EQ(DrawTutorResult::kRefused, session.ShowTutorStatus(bad));
  bad = Working("nope");
  bad.rail = "Tutor";
  EXPECT_EQ(DrawTutorResult::kRefused, session.ShowTutorStatus(bad));
  EXPECT_EQ("working", session.TakeTutorStatus()->status);
  EXPECT_EQ("line", session.TakeTutorStatus()->detail);
  EXPECT_EQ(acquires, window.acquire_count());
}

TEST(DrawTutorSessionTest, DetailKeepsOneHundredTwentyCodePoints) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);
  EXPECT_EQ(DrawTutorResult::kOk,
            session.ShowTutorStatus(Working(std::string(120, 'a'))));
  EXPECT_EQ(120u, session.TakeTutorStatus()->detail.size());

  std::string accents;
  for (int i = 0; i < 121; ++i) {
    accents += "\xC3\xA9";
  }
  EXPECT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(Working(accents)));
  EXPECT_EQ(240u, session.TakeTutorStatus()->detail.size());
  EXPECT_EQ("\xC3\xA9", session.TakeTutorStatus()->detail.substr(0, 2));
}

TEST(DrawTutorSessionTest, ShapesDrainAndDropABadSpace) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);
  EXPECT_EQ(DrawTutorResult::kRefused, session.OfferDrawShape(Shape("screen")));
  EXPECT_EQ(0u, session.pending_shapes());
  base::DictValue number;
  number.Set("coordinate_space", 1);
  const DrawTutorResult offered = session.OfferDrawShape(std::move(number));
  EXPECT_EQ(DrawTutorResult::kRefused, offered);
  ASSERT_EQ(DrawTutorResult::kOk, session.OfferDrawShape(Shape(nullptr)));
  ASSERT_EQ(DrawTutorResult::kOk, session.OfferDrawShape(Shape("overlay")));
  for (int i = 0; i < 511; ++i) {
    ASSERT_EQ(DrawTutorResult::kOk, session.OfferDrawShape(Shape("model")));
  }
  EXPECT_EQ(512u, session.pending_shapes());
  EXPECT_EQ(DrawTutorResult::kOk, session.OfferDrawShape(Shape("model")));
  EXPECT_EQ(512u, session.pending_shapes());

  const std::vector<base::DictValue> taken = session.TakeDrawShapes();
  EXPECT_EQ(512u, taken.size());
  EXPECT_EQ(nullptr, taken[0].FindString("coordinate_space"));
  EXPECT_EQ("overlay", *taken[1].FindString("coordinate_space"));
  EXPECT_TRUE(session.TakeDrawShapes().empty());
  EXPECT_EQ(0, window.acquire_count());
}

TEST(DrawTutorSessionTest, RegionsReplaceAndABadRectDoesNot) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);
  DrawControls controls;
  controls.dismiss = DrawRect{1, 2, 10, 4};
  ASSERT_EQ(DrawTutorResult::kOk, session.SetControlRegions(controls));
  EXPECT_EQ(0, window.acquire_count());
  EXPECT_EQ(10, session.controls().dismiss->width);

  DrawControls bad = controls;
  bad.actions.push_back(DrawRect{0, 0, 0, 4});
  EXPECT_EQ(DrawTutorResult::kRefused, session.SetControlRegions(bad));
  EXPECT_TRUE(session.controls().actions.empty());
  EXPECT_EQ(10, session.controls().dismiss->width);

  ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(Working("line")));
  controls.replay = DrawRect{3, 4, 5, 6};
  ASSERT_EQ(DrawTutorResult::kOk, session.SetControlRegions(controls));
  EXPECT_EQ(2, window.acquire_count());
  EXPECT_EQ(5, window.last().controls.replay->width);
}

TEST(DrawTutorSessionTest, DestroyReleasesOnlyAfterWorking) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  {
    DrawTutorSession session(&window, &engine);
  }
  EXPECT_EQ(0, window.release_count());
  {
    DrawTutorSession session(&window, &engine);
    ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(Working("line")));
  }
  EXPECT_EQ(1, window.release_count());
  EXPECT_EQ(1, window.acquire_count());
}

TEST(DrawTutorSessionTest, StartTracksAndSelectsAVisibleHud) {
  StubDrawOverlayAcquisition window;
  FakeEngine engine;
  DrawTutorSession session(&window, &engine);
  StubHudWindowAcquisition hud_window;
  HudSession hud(&hud_window);
  session.SetHudSession(&hud);
  ASSERT_EQ(HudResult::kOk, hud.Show(HudScope::Desktop()));

  std::string id = "untouched";
  EXPECT_EQ(DrawTutorResult::kRefused, session.StartAutomation("  ", &id));
  EXPECT_EQ(0, engine.starts);
  EXPECT_EQ("untouched", id);

  engine.allow = false;
  EXPECT_EQ(DrawTutorResult::kUnavailable,
            session.StartAutomation("draw this", &id));
  EXPECT_EQ("untouched", id);
  EXPECT_TRUE(session.tracked().empty());
  EXPECT_TRUE(hud.state().selected_execution_id.empty());

  engine.allow = true;
  engine.next_id = "  ";
  EXPECT_EQ(DrawTutorResult::kUnavailable,
            session.StartAutomation("draw this", &id));
  EXPECT_EQ("untouched", id);
  EXPECT_TRUE(session.tracked().empty());
  engine.next_id = "exec-1";
  ASSERT_EQ(DrawTutorResult::kOk,
            session.StartAutomation("  draw this ", &id));
  EXPECT_EQ("exec-1", id);
  EXPECT_EQ("draw this", engine.last_prompt);
  EXPECT_EQ("exec-1", session.selected_execution_id());
  EXPECT_EQ("draw this", session.tracked().front().prompt);
  EXPECT_EQ("exec-1", hud.state().selected_execution_id);
  EXPECT_EQ(0, window.acquire_count());
}

TEST(DrawTutorSessionTest, SelectRefusesAnUntrackedId) {
  StubDrawOverlayAcquisition window;
  FakeEngine engine;
  DrawTutorSession session(&window, &engine);
  EXPECT_EQ(DrawTutorResult::kRefused, session.SelectExecution(""));
  EXPECT_EQ(DrawTutorResult::kRefused, session.SelectExecution("exec-1"));

  std::string id;
  ASSERT_EQ(DrawTutorResult::kOk, session.StartAutomation("draw", &id));
  engine.next_id = "exec-2";
  ASSERT_EQ(DrawTutorResult::kOk, session.StartAutomation("again", &id));
  EXPECT_EQ("exec-2", session.selected_execution_id());
  EXPECT_EQ(2u, session.tracked().size());
  EXPECT_EQ("exec-2", session.tracked().front().execution_id);

  ASSERT_EQ(DrawTutorResult::kOk, session.SelectExecution(" exec-1 "));
  EXPECT_EQ("exec-1", session.selected_execution_id());
  EXPECT_EQ(0, window.acquire_count());
}

TEST(DrawTutorSessionTest, HudOnAnotherThreadDoesNotMoveTheSelection) {
  StubDrawOverlayAcquisition window;
  FakeEngine engine;
  DrawTutorSession session(&window, &engine);
  StubHudWindowAcquisition hud_window;
  HudSession hud(&hud_window);
  session.SetHudSession(&hud);
  ASSERT_EQ(HudResult::kOk, hud.Show(OtherThread()));

  std::string id;
  ASSERT_EQ(DrawTutorResult::kOk, session.StartAutomation("draw", &id));
  EXPECT_EQ("exec-1", session.selected_execution_id());
  EXPECT_TRUE(hud.state().selected_execution_id.empty());

  engine.next_id = "exec/2";
  ASSERT_EQ(DrawTutorResult::kOk, session.StartAutomation("slash", &id));
  EXPECT_EQ("exec/2", session.selected_execution_id());
  EXPECT_TRUE(hud.state().selected_execution_id.empty());

  EXPECT_EQ(DrawTutorResult::kScopeMismatch, session.SelectExecution("exec-1"));
  EXPECT_EQ("exec/2", session.selected_execution_id());
  EXPECT_TRUE(hud.state().selected_execution_id.empty());
}

TEST(DrawTutorSessionTest, ResumeClassifiesThenAsksTheEngine) {
  StubDrawOverlayAcquisition window;
  FakeEngine engine;
  DrawTutorSession session(&window, &engine);
  ResumeRequest request;
  request.execution_id = " exec-1 ";
  request.input_type = " confirmation ";
  request.pause_kind = " Manual ";
  request.value_type = "Aborted";
  request.step_id = " step ";

  engine.allow = false;
  EXPECT_EQ(DrawTutorResult::kUnavailable, session.SubmitResume(request));
  EXPECT_EQ(1, engine.submits);
  EXPECT_EQ(ResumeRoute::kCancel, engine.last_resume.route);
  EXPECT_EQ("exec-1", engine.last_resume.execution_id);
  EXPECT_EQ("confirmation", engine.last_resume.input_type);
  EXPECT_EQ("Manual", engine.last_resume.pause_kind);
  EXPECT_EQ("step", engine.last_resume.step_id);

  request.pause_kind = "max_iterations";
  request.value_type = "confirmation";
  request.confirmed = false;
  engine.allow = true;
  EXPECT_EQ(DrawTutorResult::kOk, session.SubmitResume(request));
  EXPECT_EQ(ResumeRoute::kCancel, engine.last_resume.route);

  request.confirmed = true;
  EXPECT_EQ(DrawTutorResult::kOk, session.SubmitResume(request));
  EXPECT_EQ(ResumeRoute::kContinue, engine.last_resume.route);

  request.pause_kind = "other";
  request.value_type = "aborted";
  EXPECT_EQ(DrawTutorResult::kOk, session.SubmitResume(request));
  EXPECT_EQ(ResumeRoute::kResume, engine.last_resume.route);

  request.execution_id = " ";
  const int submits = engine.submits;
  EXPECT_EQ(DrawTutorResult::kRefused, session.SubmitResume(request));
  EXPECT_EQ(submits, engine.submits);
}

TEST(DrawTutorSessionTest, TutorActiveAndStopStayBehindTheEngine) {
  StubDrawOverlayAcquisition window;
  FakeEngine engine;
  DrawTutorSession session(&window, &engine);
  std::vector<TutorRun> runs(1);
  size_t stopped = 9;
  engine.allow = false;
  EXPECT_EQ(DrawTutorResult::kUnavailable, session.TutorActive(&runs));
  EXPECT_EQ(1u, runs.size());
  EXPECT_EQ(DrawTutorResult::kUnavailable, session.StopTutor(&stopped));
  EXPECT_EQ(9u, stopped);

  TutorRun run;
  run.id = "run-1";
  run.kind = TutorKind::kFollow;
  run.title = "Following along";
  run.preparing = true;
  engine.runs.push_back(run);
  engine.allow = true;
  ASSERT_EQ(DrawTutorResult::kOk, session.TutorActive(&runs));
  ASSERT_EQ(1u, runs.size());
  EXPECT_EQ("run-1", runs[0].id);
  EXPECT_EQ(TutorKind::kFollow, runs[0].kind);
  EXPECT_TRUE(runs[0].preparing);
  ASSERT_EQ(DrawTutorResult::kOk, session.StopTutor(&stopped));
  EXPECT_EQ(2u, stopped);

  engine.runs.clear();
  ASSERT_EQ(DrawTutorResult::kOk, session.TutorActive(&runs));
  EXPECT_TRUE(runs.empty());
}

TEST(DrawTutorSessionTest, DecliningEngineDoesNotInventAnId) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);
  std::string id = "keep";
  EXPECT_EQ(DrawTutorResult::kUnavailable,
            session.StartAutomation("draw", &id));
  EXPECT_EQ("keep", id);
  EXPECT_TRUE(session.selected_execution_id().empty());
  size_t stopped = 4;
  EXPECT_EQ(DrawTutorResult::kUnavailable, session.StopTutor(&stopped));
  EXPECT_EQ(4u, stopped);
}

}  // namespace
}  // namespace magican::shell
