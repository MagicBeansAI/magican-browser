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
  ResumeRoute last_route = ResumeRoute::kResume;
  WheelLoanScope last_loan_scope = WheelLoanScope::kNone;
  std::string last_tab_revision;
  std::string last_execution_id;
  std::string last_input_type;
  std::string last_pause_kind;
  std::string last_step_id;
  std::optional<base::DictValue> last_answer;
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
    last_route = resume.route;
    last_loan_scope = resume.loan_scope;
    last_tab_revision = resume.tab_revision;
    last_execution_id = resume.execution_id;
    last_input_type = resume.input_type;
    last_pause_kind = resume.pause_kind;
    last_step_id = resume.step_id;
    if (resume.answer.has_value()) {
      last_answer = resume.answer->Clone();
    } else {
      last_answer.reset();
    }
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

class HoldingDrawOverlay : public DrawOverlayAcquisition {
 public:
  ~HoldingDrawOverlay() override = default;

  bool Acquire(const DrawPresentation& presentation) override {
    ++acquire_count_;
    last_ = presentation;
    return fail_after == 0 || acquire_count_ <= fail_after;
  }

  void Update(const DrawPresentation& presentation) override {
    last_ = presentation;
  }

  void Release() override { ++release_count_; }

  int acquire_count() const { return acquire_count_; }
  int release_count() const { return release_count_; }
  const DrawPresentation& last() const { return last_; }

  // Zero accepts every ask. One accepts the first and declines the rest.
  int fail_after = 0;

 private:
  int acquire_count_ = 0;
  int release_count_ = 0;
  DrawPresentation last_;
};

base::DictValue Answer(const char* type) {
  base::DictValue answer;
  answer.Set("type", type);
  return answer;
}

ResumeRequest Ask(const char* pause_kind, base::DictValue answer) {
  ResumeRequest request;
  request.execution_id = " exec-1 ";
  request.input_type = " confirmation ";
  request.pause_kind = pause_kind;
  request.step_id = " step ";
  request.answer = std::move(answer);
  return request;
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
  EXPECT_FALSE(session.window_wanted());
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
  EXPECT_EQ(1, window.acquire_count());
  EXPECT_FALSE(session.window_wanted());
  EXPECT_EQ("working", window.last().status);

  TutorStatus later;
  later.status = "idle";
  later.canvas_mode = "screen_overlay";
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(later));
  EXPECT_EQ(1, window.acquire_count());
  EXPECT_EQ(0, window.release_count());
  EXPECT_FALSE(session.window_wanted());
  EXPECT_EQ("working", window.last().status);
  EXPECT_EQ("idle", session.TakeTutorStatus()->status);
  EXPECT_EQ("screen_overlay", session.TakeTutorStatus()->canvas_mode);

  ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(Working("again")));
  EXPECT_EQ(2, window.acquire_count());
  EXPECT_FALSE(session.window_wanted());
}

TEST(DrawTutorSessionTest, IdleOnAHeldWindowRecordsStatusWithoutAsking) {
  HoldingDrawOverlay window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(Working("line")));
  EXPECT_TRUE(session.window_wanted());
  EXPECT_TRUE(session.window_acquired());
  EXPECT_EQ(1, window.acquire_count());
  EXPECT_EQ("working", window.last().status);

  TutorStatus later;
  later.status = "idle";
  later.detail = "done";
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(later));
  EXPECT_EQ(1, window.acquire_count());
  EXPECT_TRUE(session.window_wanted());
  EXPECT_TRUE(session.window_acquired());
  EXPECT_EQ("idle", window.last().status);
  EXPECT_EQ("done", window.last().detail);
  EXPECT_TRUE(window.last().visible);
  EXPECT_EQ("idle", session.TakeTutorStatus()->status);
  EXPECT_EQ("done", session.TakeTutorStatus()->detail);

  DrawControls controls;
  controls.replay = DrawRect{3, 4, 5, 6};
  ASSERT_EQ(DrawTutorResult::kOk, session.SetControlRegions(controls));
  EXPECT_EQ(2, window.acquire_count());
  EXPECT_EQ(5, window.last().controls.replay->width);
  EXPECT_EQ("idle", window.last().status);
  EXPECT_TRUE(session.window_acquired());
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
  EXPECT_FALSE(session.window_wanted());
  controls.replay = DrawRect{3, 4, 5, 6};
  ASSERT_EQ(DrawTutorResult::kOk, session.SetControlRegions(controls));
  EXPECT_EQ(1, window.acquire_count());
  EXPECT_EQ(5, session.controls().replay->width);
}

TEST(DrawTutorSessionTest, DestroyReleasesOnlyAHeldWindow) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  {
    DrawTutorSession session(&window, &engine);
  }
  EXPECT_EQ(0, window.release_count());
  {
    DrawTutorSession session(&window, &engine);
    ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(Working("line")));
    EXPECT_FALSE(session.window_acquired());
  }
  EXPECT_EQ(0, window.release_count());
  EXPECT_EQ(1, window.acquire_count());

  HoldingDrawOverlay held;
  {
    DrawTutorSession session(&held, &engine);
    ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(Working("line")));
    EXPECT_TRUE(session.window_acquired());
  }
  EXPECT_EQ(1, held.release_count());
  EXPECT_EQ(1, held.acquire_count());
}

TEST(DrawTutorSessionTest, AFailedRefreshDoesNotDropAHeldWindow) {
  HoldingDrawOverlay window;
  window.fail_after = 1;
  DecliningDrawTutorEngine engine;
  {
    DrawTutorSession session(&window, &engine);
    ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(Working("line")));
    EXPECT_TRUE(session.window_acquired());
    DrawControls controls;
    controls.dismiss = DrawRect{1, 2, 3, 4};
    ASSERT_EQ(DrawTutorResult::kOk, session.SetControlRegions(controls));
    EXPECT_EQ(2, window.acquire_count());
    EXPECT_TRUE(session.window_wanted());
    EXPECT_TRUE(session.window_acquired());
  }
  EXPECT_EQ(1, window.release_count());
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

  base::DictValue aborted = Answer(" Aborted ");
  aborted.Set("reason", "closed");
  engine.allow = false;
  EXPECT_EQ(DrawTutorResult::kUnavailable,
            session.SubmitResume(Ask(" Manual ", std::move(aborted))));
  EXPECT_EQ(1, engine.submits);
  EXPECT_EQ(ResumeRoute::kCancel, engine.last_route);
  EXPECT_EQ("exec-1", engine.last_execution_id);
  EXPECT_EQ("confirmation", engine.last_input_type);
  EXPECT_EQ("Manual", engine.last_pause_kind);
  EXPECT_EQ("step", engine.last_step_id);
  ASSERT_TRUE(engine.last_answer.has_value());
  EXPECT_EQ(" Aborted ", *engine.last_answer->FindString("type"));
  EXPECT_EQ("closed", *engine.last_answer->FindString("reason"));

  base::DictValue denied = Answer("confirmation");
  denied.Set("confirmed", false);
  engine.allow = true;
  EXPECT_EQ(DrawTutorResult::kOk,
            session.SubmitResume(Ask("Manual", std::move(denied))));
  EXPECT_EQ(ResumeRoute::kCancel, engine.last_route);
  ASSERT_TRUE(engine.last_answer.has_value());
  ASSERT_TRUE(engine.last_answer->FindBool("confirmed").has_value());
  EXPECT_FALSE(engine.last_answer->FindBool("confirmed").value());

  base::DictValue allowed = Answer("Confirmation");
  allowed.Set("confirmed", true);
  EXPECT_EQ(DrawTutorResult::kOk,
            session.SubmitResume(Ask("max_iterations", std::move(allowed))));
  EXPECT_EQ(ResumeRoute::kContinue, engine.last_route);

  base::DictValue text = Answer("text");
  text.Set("value", "because the limit is 4");
  EXPECT_EQ(DrawTutorResult::kOk,
            session.SubmitResume(Ask("manual", std::move(text))));
  EXPECT_EQ(ResumeRoute::kContinue, engine.last_route);
  ASSERT_TRUE(engine.last_answer.has_value());
  EXPECT_EQ("text", *engine.last_answer->FindString("type"));
  EXPECT_EQ("because the limit is 4", *engine.last_answer->FindString("value"));

  EXPECT_EQ(DrawTutorResult::kOk,
            session.SubmitResume(Ask("other", Answer("aborted"))));
  EXPECT_EQ(ResumeRoute::kResume, engine.last_route);
  ASSERT_TRUE(engine.last_answer.has_value());
  EXPECT_EQ("aborted", *engine.last_answer->FindString("type"));

  ResumeRequest blank;
  blank.execution_id = " ";
  blank.input_type = "text";
  blank.answer = Answer("text");
  const int submits = engine.submits;
  EXPECT_EQ(DrawTutorResult::kRefused, session.SubmitResume(std::move(blank)));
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

LessonStepTarget SampleStep() {
  LessonStepTarget step;
  step.lesson_id = "run-1";
  step.execution_id = "exec-1";
  step.tab_revision = "rev-7";
  step.step_id = "core";
  step.step_index = 2;
  step.step_count = 5;
  step.title = "Pull statements";
  step.instruction = "Open Billing and choose Invoices.";
  step.element_rect = DrawRect{100, 80, 200, 40};
  step.cursor_x = 150;
  step.cursor_y = 100;
  return step;
}

TEST(DrawTutorSessionTest, LessonStepDrawsGhostCursorAndCoachCardForExactTab) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);

  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
  ASSERT_TRUE(session.active_lesson_step().has_value());
  const auto shapes = session.TakeDrawShapes();
  ASSERT_EQ(3u, shapes.size());
  EXPECT_EQ("element_highlight", *shapes[0].FindString("type"));
  EXPECT_EQ("ghost_cursor", *shapes[1].FindString("type"));
  EXPECT_EQ("coach_card", *shapes[2].FindString("type"));
  for (const auto& shape : shapes) {
    EXPECT_EQ("overlay", *shape.FindString("coordinate_space"));
    EXPECT_EQ("run-1", *shape.FindString("lesson_id"));
    EXPECT_EQ("rev-7", *shape.FindString("tab_revision"));
  }
  EXPECT_EQ(150.0, *shapes[1].FindDouble("x"));
  EXPECT_EQ(100.0, *shapes[1].FindDouble("y"));
  EXPECT_EQ("step 2 of 5", *shapes[2].FindString("progress"));

  // Re-applying the identical step is idempotent.
  EXPECT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
  EXPECT_EQ(0u, session.pending_shapes());

  // A moved rect or cursor on the same step redraws the overlay.
  auto moved = SampleStep();
  moved.element_rect = DrawRect{140, 120, 180, 36};
  moved.cursor_x = 200;
  moved.cursor_y = 138;
  moved.instruction = "Click Invoices now.";
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(moved));
  const auto redrawn = session.TakeDrawShapes();
  ASSERT_EQ(4u, redrawn.size());
  EXPECT_EQ("clear_lesson_overlay", *redrawn[0].FindString("type"));
  EXPECT_EQ(200.0, *redrawn[2].FindDouble("x"));
  EXPECT_EQ("Click Invoices now.", *redrawn[3].FindString("body"));
}

TEST(DrawTutorSessionTest, LessonStepRejectsBadTargetsWithoutMutatingState) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);

  auto bad_index = SampleStep();
  bad_index.step_index = 6;
  EXPECT_EQ(DrawTutorResult::kRefused, session.ShowLessonStep(bad_index));

  auto no_tab = SampleStep();
  no_tab.tab_revision = " ";
  EXPECT_EQ(DrawTutorResult::kRefused, session.ShowLessonStep(no_tab));

  auto no_execution = SampleStep();
  no_execution.execution_id = " ";
  EXPECT_EQ(DrawTutorResult::kRefused, session.ShowLessonStep(no_execution));

  auto off_target = SampleStep();
  off_target.cursor_x = 400;
  EXPECT_EQ(DrawTutorResult::kRefused, session.ShowLessonStep(off_target));

  auto empty_rect = SampleStep();
  empty_rect.element_rect.width = 0;
  EXPECT_EQ(DrawTutorResult::kRefused, session.ShowLessonStep(empty_rect));

  EXPECT_FALSE(session.active_lesson_step().has_value());
  EXPECT_EQ(0u, session.pending_shapes());
}

TEST(DrawTutorSessionTest, LessonStepClearsOnlyForMatchingTabAndOnIdle) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
  session.TakeDrawShapes();

  EXPECT_EQ(DrawTutorResult::kRefused,
            session.ClearLessonStep("run-1", "rev-old"));
  EXPECT_TRUE(session.active_lesson_step().has_value());

  ASSERT_EQ(DrawTutorResult::kOk, session.ClearLessonStep("run-1", "rev-7"));
  EXPECT_FALSE(session.active_lesson_step().has_value());
  const auto cleared = session.TakeDrawShapes();
  ASSERT_EQ(1u, cleared.size());
  EXPECT_EQ("clear_lesson_overlay", *cleared[0].FindString("type"));

  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
  session.TakeDrawShapes();
  TutorStatus idle;
  idle.status = "idle";
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(idle));
  EXPECT_FALSE(session.active_lesson_step().has_value());
  const auto idle_shapes = session.TakeDrawShapes();
  ASSERT_EQ(1u, idle_shapes.size());
  EXPECT_EQ("clear_lesson_overlay", *idle_shapes[0].FindString("type"));
}

base::DictValue LoanAnswer(const char* scope) {
  base::DictValue answer = Answer("confirmation");
  answer.Set("confirmed", true);
  answer.Set("scope", scope);
  return answer;
}

ResumeRequest LoanAsk(const char* scope, const char* tab_revision) {
  ResumeRequest request = Ask("manual", LoanAnswer(scope));
  request.step_id = " core ";
  request.tab_revision = tab_revision;
  return request;
}

TEST(DrawTutorSessionTest, ShowMeGrantsOneStepWheelLoanUntilStepAdvances) {
  StubDrawOverlayAcquisition window;
  FakeEngine engine;
  std::vector<std::optional<WheelLoan>> events;
  DrawTutorSession session(&window, &engine);
  session.SetWheelLoanCallback(base::BindRepeating(
      [](std::vector<std::optional<WheelLoan>>* log,
         const std::optional<WheelLoan>& loan) { log->push_back(loan); },
      &events));

  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
  ASSERT_EQ(DrawTutorResult::kOk,
            session.SubmitResume(LoanAsk("one_step", " rev-7 ")));
  EXPECT_EQ(WheelLoanScope::kOneStep, engine.last_loan_scope);
  EXPECT_EQ("rev-7", engine.last_tab_revision);
  ASSERT_TRUE(session.active_wheel_loan().has_value());
  EXPECT_EQ(WheelLoanScope::kOneStep, session.active_wheel_loan()->scope);
  EXPECT_EQ("exec-1", session.active_wheel_loan()->execution_id);
  EXPECT_EQ("core", session.active_wheel_loan()->step_id);
  EXPECT_EQ(2u, session.active_wheel_loan()->granted_at_step);
  EXPECT_TRUE(
      session.WheelLoanCoversStep("exec-1", "run-1", "rev-7", "core", 2));
  EXPECT_FALSE(
      session.WheelLoanCoversStep("exec-2", "run-1", "rev-7", "core", 2));
  EXPECT_FALSE(
      session.WheelLoanCoversStep("exec-1", "run-1", "rev-7", "other", 2));
  EXPECT_FALSE(
      session.WheelLoanCoversStep("exec-1", "run-1", "rev-7", "core", 3));
  ASSERT_EQ(1u, events.size());
  ASSERT_TRUE(events[0].has_value());

  // Redrawing the same step at a new target keeps the one-step loan.
  auto moved = SampleStep();
  moved.cursor_x = 160;
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(moved));
  EXPECT_EQ(1u, events.size());

  // A different step id at the same ordinal ends the one-step loan.
  auto same_ordinal = SampleStep();
  same_ordinal.step_id = "other-step";
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(same_ordinal));
  EXPECT_FALSE(session.active_wheel_loan().has_value());
  ASSERT_EQ(2u, events.size());
  EXPECT_FALSE(events[1].has_value());

  auto regrant = LoanAsk("one_step", "rev-7");
  regrant.step_id = "other-step";
  ASSERT_EQ(DrawTutorResult::kOk, session.SubmitResume(std::move(regrant)));
  auto next = same_ordinal;
  next.step_index = 3;
  next.step_id = "submit";
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(next));
  EXPECT_FALSE(session.active_wheel_loan().has_value());
  ASSERT_EQ(4u, events.size());
  EXPECT_FALSE(events[3].has_value());
}

TEST(DrawTutorSessionTest, CopilotLessonLoanSurvivesStepsAndEndsWithLesson) {
  StubDrawOverlayAcquisition window;
  FakeEngine engine;
  std::vector<std::optional<WheelLoan>> events;
  {
    DrawTutorSession session(&window, &engine);
    session.SetWheelLoanCallback(base::BindRepeating(
        [](std::vector<std::optional<WheelLoan>>* log,
           const std::optional<WheelLoan>& loan) { log->push_back(loan); },
        &events));

    ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
    ASSERT_EQ(DrawTutorResult::kOk,
              session.SubmitResume(LoanAsk("rest_of_lesson", "rev-7")));
    EXPECT_EQ(WheelLoanScope::kRestOfLesson, engine.last_loan_scope);

    auto next = SampleStep();
    next.step_index = 3;
    next.step_id = "submit";
    ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(next));
    ASSERT_TRUE(session.active_wheel_loan().has_value());
    EXPECT_TRUE(
        session.WheelLoanCoversStep("exec-1", "run-1", "rev-7", "submit", 3));
    EXPECT_FALSE(
        session.WheelLoanCoversStep("exec-1", "run-1", "rev-old", "submit", 3));
    // The previously displayed step is stale once the lesson has advanced.
    EXPECT_FALSE(
        session.WheelLoanCoversStep("exec-1", "run-1", "rev-7", "core", 2));
    EXPECT_EQ(1u, events.size());

    ASSERT_EQ(DrawTutorResult::kOk, session.ClearLessonStep("run-1", "rev-7"));
    EXPECT_FALSE(session.active_wheel_loan().has_value());
    ASSERT_EQ(2u, events.size());
    EXPECT_FALSE(events[1].has_value());

    ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
    ASSERT_EQ(DrawTutorResult::kOk,
              session.SubmitResume(LoanAsk("rest_of_lesson", "rev-7")));
    TutorStatus idle;
    idle.status = "idle";
    ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(idle));
    EXPECT_FALSE(session.active_wheel_loan().has_value());
    ASSERT_EQ(4u, events.size());
    EXPECT_FALSE(events[3].has_value());

    ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
    ASSERT_EQ(DrawTutorResult::kOk,
              session.SubmitResume(LoanAsk("rest_of_lesson", "rev-7")));
  }
  // Destroying the session revokes the loan before the callback goes away.
  ASSERT_EQ(6u, events.size());
  EXPECT_TRUE(events[4].has_value());
  EXPECT_FALSE(events[5].has_value());
}

TEST(DrawTutorSessionTest, WheelLoanRefusedWithoutMatchingStepOrConfirmation) {
  StubDrawOverlayAcquisition window;
  FakeEngine engine;
  DrawTutorSession session(&window, &engine);

  // No lesson step on screen: the engine is never asked.
  EXPECT_EQ(DrawTutorResult::kRefused,
            session.SubmitResume(LoanAsk("one_step", "rev-7")));
  EXPECT_EQ(0, engine.submits);

  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
  EXPECT_EQ(DrawTutorResult::kRefused,
            session.SubmitResume(LoanAsk("rest_of_lesson", "rev-old")));
  EXPECT_EQ(DrawTutorResult::kRefused,
            session.SubmitResume(LoanAsk("one_step", " ")));
  auto wrong_execution = LoanAsk("one_step", "rev-7");
  wrong_execution.execution_id = "exec-other";
  EXPECT_EQ(DrawTutorResult::kRefused,
            session.SubmitResume(std::move(wrong_execution)));
  auto wrong_step = LoanAsk("one_step", "rev-7");
  wrong_step.step_id = "other-step";
  EXPECT_EQ(DrawTutorResult::kRefused,
            session.SubmitResume(std::move(wrong_step)));
  auto blank_step = LoanAsk("one_step", "rev-7");
  blank_step.step_id = " ";
  EXPECT_EQ(DrawTutorResult::kRefused,
            session.SubmitResume(std::move(blank_step)));
  EXPECT_EQ(0, engine.submits);
  EXPECT_FALSE(session.active_wheel_loan().has_value());

  // A declined confirmation is a cancel, never a loan.
  base::DictValue denied = Answer("confirmation");
  denied.Set("confirmed", false);
  denied.Set("scope", "rest_of_lesson");
  ResumeRequest denied_ask = Ask("manual", std::move(denied));
  denied_ask.tab_revision = "rev-7";
  ASSERT_EQ(DrawTutorResult::kOk, session.SubmitResume(std::move(denied_ask)));
  EXPECT_EQ(ResumeRoute::kCancel, engine.last_route);
  EXPECT_EQ(WheelLoanScope::kNone, engine.last_loan_scope);
  EXPECT_FALSE(session.active_wheel_loan().has_value());

  // An engine decline does not leave the wheel lent.
  engine.allow = false;
  EXPECT_EQ(DrawTutorResult::kUnavailable,
            session.SubmitResume(LoanAsk("one_step", "rev-7")));
  EXPECT_FALSE(session.active_wheel_loan().has_value());

  // Cancelling the execution that holds the loan returns the wheel
  // immediately, even when the engine is unavailable.
  engine.allow = true;
  ASSERT_EQ(DrawTutorResult::kOk,
            session.SubmitResume(LoanAsk("one_step", "rev-7")));
  ASSERT_TRUE(session.active_wheel_loan().has_value());
  engine.allow = false;
  EXPECT_EQ(DrawTutorResult::kUnavailable,
            session.SubmitResume(Ask("manual", Answer("aborted"))));
  EXPECT_FALSE(session.active_wheel_loan().has_value());

  // StopTutor also revokes local wheel authority when the engine is down.
  engine.allow = true;
  ASSERT_EQ(DrawTutorResult::kOk,
            session.SubmitResume(LoanAsk("rest_of_lesson", "rev-7")));
  ASSERT_TRUE(session.active_wheel_loan().has_value());
  engine.allow = false;
  size_t stopped = 0;
  EXPECT_EQ(DrawTutorResult::kUnavailable, session.StopTutor(&stopped));
  EXPECT_FALSE(session.active_wheel_loan().has_value());
}

TEST(DrawTutorSessionTest, LessonStepCallbackTracksOverlayLifetime) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  std::vector<std::optional<LessonStepTarget>> events;
  {
    DrawTutorSession session(&window, &engine);
    session.SetLessonStepCallback(base::BindRepeating(
        [](std::vector<std::optional<LessonStepTarget>>* log,
           const std::optional<LessonStepTarget>& step) {
          log->push_back(step);
        },
        &events));

    ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
    ASSERT_EQ(1u, events.size());
    ASSERT_TRUE(events.back().has_value());
    EXPECT_EQ("exec-1", events.back()->execution_id);

    auto moved = SampleStep();
    moved.cursor_x = 160;
    ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(moved));
    EXPECT_EQ(2u, events.size());

    ASSERT_EQ(DrawTutorResult::kOk, session.ClearLessonStep("run-1", "rev-7"));
    ASSERT_EQ(3u, events.size());
    EXPECT_FALSE(events.back().has_value());

    ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
    TutorStatus idle;
    idle.status = "idle";
    ASSERT_EQ(DrawTutorResult::kOk, session.ShowTutorStatus(idle));
    ASSERT_EQ(5u, events.size());
    EXPECT_FALSE(events.back().has_value());

    ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
    EXPECT_EQ(6u, events.size());
  }
  ASSERT_EQ(7u, events.size());
  EXPECT_FALSE(events.back().has_value());
}

TEST(DrawTutorSessionTest, CoachCardCarriesWhyNameAndExpandedFlag) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);

  auto step = SampleStep();
  step.why = "Alerts live under Billing, not Team.";
  step.target_name = "New alert button";
  step.why_expanded = true;
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(std::move(step)));
  const auto shapes = session.TakeDrawShapes();
  ASSERT_EQ(3u, shapes.size());
  EXPECT_EQ("Alerts live under Billing, not Team.",
            *shapes[2].FindString("why"));
  EXPECT_EQ("New alert button", *shapes[2].FindString("name"));
  EXPECT_TRUE(*shapes[2].FindBool("why_expanded"));
  EXPECT_TRUE(session.active_lesson_step()->why_expanded);
}

TEST(DrawTutorSessionTest, WhyToggleExpandsAndCollapsesWithoutShapes) {
  HoldingDrawOverlay window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);

  EXPECT_EQ(DrawTutorResult::kRefused, session.ToggleWhy());

  auto step = SampleStep();
  step.why = "Because billing owns alerts.";
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(step));
  EXPECT_FALSE(window.last().lesson_step->why_expanded);

  ASSERT_EQ(DrawTutorResult::kOk, session.ToggleWhy());
  EXPECT_TRUE(session.active_lesson_step()->why_expanded);
  EXPECT_TRUE(window.last().lesson_step->why_expanded);
  EXPECT_EQ(0u, session.pending_shapes());

  ASSERT_EQ(DrawTutorResult::kOk, session.ToggleWhy());
  EXPECT_FALSE(session.active_lesson_step()->why_expanded);
  EXPECT_FALSE(window.last().lesson_step->why_expanded);
}

TEST(DrawTutorSessionTest, ShowMePulsesOnceAndLendsTheWheelForOneStep) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  std::vector<std::optional<WheelLoan>> events;
  DrawTutorSession session(&window, &engine);
  session.SetWheelLoanCallback(base::BindRepeating(
      [](std::vector<std::optional<WheelLoan>>* log,
         const std::optional<WheelLoan>& loan) { log->push_back(loan); },
      &events));

  EXPECT_EQ(DrawTutorResult::kRefused, session.ShowMe());

  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowMe());
  const auto shapes = session.TakeDrawShapes();
  ASSERT_EQ(4u, shapes.size());
  EXPECT_EQ("show_me_pulse", *shapes[3].FindString("type"));
  EXPECT_EQ("overlay", *shapes[3].FindString("coordinate_space"));
  EXPECT_EQ(150.0, *shapes[3].FindDouble("x"));
  EXPECT_EQ(100.0, *shapes[3].FindDouble("y"));

  ASSERT_TRUE(session.active_wheel_loan().has_value());
  EXPECT_EQ(WheelLoanScope::kOneStep, session.active_wheel_loan()->scope);
  EXPECT_EQ("core", session.active_wheel_loan()->step_id);
  EXPECT_TRUE(
      session.WheelLoanCoversStep("exec-1", "run-1", "rev-7", "core", 2));
  ASSERT_EQ(1u, events.size());

  // A second demonstration of the same step is idempotent: no new pulse
  // shape is queued beyond this call, and the loan does not re-fire.
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowMe());
  EXPECT_EQ(1u, session.pending_shapes());
  EXPECT_EQ(1u, events.size());

  // The lesson advancing past the demonstrated step returns the wheel.
  auto next = SampleStep();
  next.step_index = 3;
  next.step_id = "submit";
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(next));
  EXPECT_FALSE(session.active_wheel_loan().has_value());
  ASSERT_EQ(2u, events.size());
  EXPECT_FALSE(events[1].has_value());
}

TEST(DrawTutorSessionTest, ShowMeRefusesWhenTheTargetIsNotOnThePage) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);

  auto missing = SampleStep();
  missing.target_missing = true;
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(missing));
  session.TakeDrawShapes();
  EXPECT_EQ(DrawTutorResult::kRefused, session.ShowMe());
  EXPECT_FALSE(session.active_wheel_loan().has_value());
  EXPECT_EQ(0u, session.pending_shapes());
}

TEST(DrawTutorSessionTest, CopilotDoStepSubmitsOneStepResumeThroughTheEngine) {
  StubDrawOverlayAcquisition window;
  FakeEngine engine;
  DrawTutorSession session(&window, &engine);

  EXPECT_EQ(DrawTutorResult::kRefused, session.CopilotDoStep());
  EXPECT_EQ(0, engine.submits);

  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
  ASSERT_EQ(DrawTutorResult::kOk, session.CopilotDoStep());
  EXPECT_EQ(1, engine.submits);
  EXPECT_EQ("lesson_step", engine.last_input_type);
  EXPECT_EQ("rev-7", engine.last_tab_revision);
  EXPECT_EQ("core", engine.last_step_id);
  EXPECT_EQ(WheelLoanScope::kOneStep, engine.last_loan_scope);
  ASSERT_TRUE(engine.last_answer.has_value());
  EXPECT_TRUE(*engine.last_answer->FindBool("confirmed"));
  EXPECT_EQ("one_step", *engine.last_answer->FindString("scope"));

  ASSERT_TRUE(session.active_wheel_loan().has_value());
  EXPECT_EQ(WheelLoanScope::kOneStep, session.active_wheel_loan()->scope);
  EXPECT_TRUE(
      session.WheelLoanCoversStep("exec-1", "run-1", "rev-7", "core", 2));
}

TEST(DrawTutorSessionTest, CopilotDoStepDeclineLeavesTheCardAndNoLoan) {
  StubDrawOverlayAcquisition window;
  FakeEngine engine;
  DrawTutorSession session(&window, &engine);

  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
  engine.allow = false;
  EXPECT_EQ(DrawTutorResult::kUnavailable, session.CopilotDoStep());
  // The card stays and the wheel is not lent.
  EXPECT_TRUE(session.active_lesson_step().has_value());
  EXPECT_FALSE(session.active_wheel_loan().has_value());
}

TEST(DrawTutorSessionTest, MissingTargetPaintsTopCardWithoutMark) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);

  auto missing = SampleStep();
  missing.target_missing = true;
  missing.element_rect = DrawRect{};
  missing.cursor_x = 0;
  missing.cursor_y = 0;
  missing.target_name = "Save alert";
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(missing));
  const auto shapes = session.TakeDrawShapes();
  ASSERT_EQ(1u, shapes.size());
  EXPECT_EQ("coach_card", *shapes[0].FindString("type"));
  EXPECT_TRUE(*shapes[0].FindBool("missing"));
  EXPECT_FALSE(shapes[0].contains("anchor"));
  EXPECT_EQ("Save alert", *shapes[0].FindString("name"));
  EXPECT_TRUE(session.active_lesson_step()->target_missing);

  // Clearing needs the same ids as any other step.
  EXPECT_EQ(DrawTutorResult::kRefused,
            session.ClearLessonStep("run-1", "rev-old"));
  EXPECT_EQ(DrawTutorResult::kOk, session.ClearLessonStep("run-1", "rev-7"));
}

TEST(DrawTutorSessionTest, ResolvedNameUpgradesMissingTargetToAnchoredCard) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  DrawTutorSession session(&window, &engine);

  auto missing = SampleStep();
  missing.target_missing = true;
  missing.element_rect = DrawRect{};
  missing.cursor_x = 0;
  missing.cursor_y = 0;
  missing.target_name = "Save alert";
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(missing));
  ASSERT_TRUE(session.TakeDrawShapes()[0].FindBool("missing").value_or(false));

  // The controller's name-resolution reply re-presents the same step with
  // a resolved rect: the missing card gives way to the full anchored
  // presentation.
  auto resolved = missing;
  resolved.target_missing = false;
  resolved.element_rect = DrawRect{100, 80, 200, 40};
  resolved.cursor_x = 200;
  resolved.cursor_y = 100;
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(resolved));
  ASSERT_FALSE(session.active_lesson_step()->target_missing);
  const auto shapes = session.TakeDrawShapes();
  ASSERT_EQ(4u, shapes.size());
  EXPECT_EQ("clear_lesson_overlay", *shapes[0].FindString("type"));
  EXPECT_EQ("element_highlight", *shapes[1].FindString("type"));
  EXPECT_EQ("ghost_cursor", *shapes[2].FindString("type"));
  EXPECT_EQ("coach_card", *shapes[3].FindString("type"));
  EXPECT_FALSE(shapes[3].contains("missing"));
  EXPECT_TRUE(shapes[3].contains("anchor"));
}

TEST(DrawTutorSessionTest, SkipLessonStepClearsOverlayAndLoan) {
  StubDrawOverlayAcquisition window;
  DecliningDrawTutorEngine engine;
  std::vector<std::optional<WheelLoan>> events;
  DrawTutorSession session(&window, &engine);
  session.SetWheelLoanCallback(base::BindRepeating(
      [](std::vector<std::optional<WheelLoan>>* log,
         const std::optional<WheelLoan>& loan) { log->push_back(loan); },
      &events));

  EXPECT_EQ(DrawTutorResult::kRefused, session.SkipLessonStep());

  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
  ASSERT_EQ(DrawTutorResult::kOk, session.ShowMe());
  ASSERT_TRUE(session.active_wheel_loan().has_value());

  ASSERT_EQ(DrawTutorResult::kOk, session.SkipLessonStep());
  EXPECT_FALSE(session.active_lesson_step().has_value());
  EXPECT_FALSE(session.active_wheel_loan().has_value());
  ASSERT_EQ(2u, events.size());
  EXPECT_FALSE(events[1].has_value());
  const auto shapes = session.TakeDrawShapes();
  ASSERT_EQ(1u, shapes.size());
  EXPECT_EQ("clear_lesson_overlay", *shapes[0].FindString("type"));
}

TEST(DrawTutorSessionTest, StopLessonClearsStepAndStopsTutor) {
  StubDrawOverlayAcquisition window;
  FakeEngine engine;
  DrawTutorSession session(&window, &engine);

  size_t stopped = 0;
  EXPECT_EQ(DrawTutorResult::kRefused, session.StopLesson(&stopped));

  ASSERT_EQ(DrawTutorResult::kOk, session.ShowLessonStep(SampleStep()));
  ASSERT_EQ(DrawTutorResult::kOk, session.CopilotDoStep());
  ASSERT_TRUE(session.active_wheel_loan().has_value());

  ASSERT_EQ(DrawTutorResult::kOk, session.StopLesson(&stopped));
  EXPECT_EQ(2u, stopped);
  EXPECT_FALSE(session.active_lesson_step().has_value());
  EXPECT_FALSE(session.active_wheel_loan().has_value());
}

}  // namespace
}  // namespace magican::shell
