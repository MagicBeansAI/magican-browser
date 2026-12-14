// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_DRAW_TUTOR_SESSION_H_
#define CHROME_BROWSER_MAGICAN_SHELL_DRAW_TUTOR_SESSION_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/values.h"
#include "chrome/browser/magican/shell/hud_session.h"

namespace magican::shell {

// Why a draw or Tutor command stopped. A bad argument is a refusal.
// The engine seam declining is unavailable, and the session is unchanged.
// A scope mismatch means the HUD is showing a different thread.
enum class DrawTutorResult {
  kOk,
  kRefused,
  kScopeMismatch,
  kUnavailable,
};

// One control the draw page reported. Width and height are positive.
struct DrawRect {
  double x = 0;
  double y = 0;
  double width = 0;
  double height = 0;

  bool operator==(const DrawRect&) const = default;
};

// The page's hit targets. Empty optionals stay empty. This session
// stores them. It does not change the helper panel's click-through.
struct DrawControls {
  std::optional<DrawRect> dismiss;
  std::optional<DrawRect> keep_showing;
  std::optional<DrawRect> replay;
  std::optional<DrawRect> deeper;
  std::vector<DrawRect> actions;
};

// One active Personal Tutor step bound to its lesson run and the exact tab
// revision captured at Teach start (slice 1). The browser owns the coach
// card, element highlight, and ghost cursor drawn for this step; a tab
// navigation or lesson change must clear it before a stale target is shown.
struct LessonStepTarget {
  std::string lesson_id;
  // Presentation-only Stage lessons have a Stage ID and no Wheel execution.
  std::string stage_id;
  std::string execution_id;
  std::string tab_revision;
  // Raw automation::TabKey of the source tab that produced this step.
  int producer_tab = 0;
  std::string step_id;
  size_t step_index = 0;  // 1-based N in "step N of M".
  size_t step_count = 0;  // M in "step N of M".
  std::string title;
  std::string instruction;
  // One line of "why" for this step, expanded inline by the Why? action.
  std::string why;
  // Accessible name of the recorded target. Carried as the fallback for
  // target lookup; this tree does not resolve it.
  std::string target_name;
  // True when the page side reported the recorded element absent. The card
  // then sits at the top of the page area and element_rect/cursor stay 0.
  bool target_missing = false;
  // Last Why? toggle, echoed on the coach card presentation.
  bool why_expanded = false;
  DrawRect element_rect;
  // Cursor tip in the same overlay coordinate space. Must lie inside
  // element_rect so the ghost cursor can never drift off the target.
  // Ignored when `target_missing`.
  double cursor_x = 0;
  double cursor_y = 0;

  bool operator==(const LessonStepTarget&) const = default;
};

// How long a lesson resume may hold the tab's wheel for the agent.
enum class WheelLoanScope {
  kNone,
  kOneStep,
  kRestOfLesson,
};

// A wheel loan granted by "Show me" or "Copilot: do it" for one exact
// lesson, tab revision, and execution. A one-step loan expires when the
// lesson advances past granted_at_step. A lesson-scoped loan lasts until
// the lesson ends, the tab revision changes, or the run stops.
struct WheelLoan {
  std::string lesson_id;
  std::string tab_revision;
  std::string execution_id;
  std::string step_id;
  WheelLoanScope scope = WheelLoanScope::kNone;
  size_t granted_at_step = 0;  // 1-based LessonStepTarget::step_index.

  bool operator==(const WheelLoan&) const = default;
};

// Tutor status after normalization. Empty strings are absent fields.
// `status` is "working" or "idle".
struct TutorStatus {
  std::string status;
  std::string session_id;
  std::string canvas_mode;
  std::string rail;
  std::string detail;
};

// What the browser asks the signed draw overlay to show. Lane H creates
// that window, after G6. This slice only records the request.
struct DrawPresentation {
  bool visible = false;
  bool blackboard = false;
  std::string status;
  std::string session_id;
  std::string canvas_mode;
  std::string rail;
  std::string detail;
  std::string selected_execution_id;
  DrawControls controls;
  std::optional<LessonStepTarget> lesson_step;
};

// Production acquisition waits on lane H. Acquire updates one window.
// It is not a refcount. Release runs once, when this session ends
// after it has asked for the window.
class DrawOverlayAcquisition {
 public:
  virtual ~DrawOverlayAcquisition();

  // False when no signed window was acquired.
  virtual bool Acquire(const DrawPresentation& presentation) = 0;
  // Updates the presentation on a window already held. Not a show.
  virtual void Update(const DrawPresentation& presentation) = 0;
  virtual void Release() = 0;
};

// Records the request and declines the signed window. It does not
// create an NSPanel and it does not call the supervisor.
class StubDrawOverlayAcquisition : public DrawOverlayAcquisition {
 public:
  StubDrawOverlayAcquisition();
  ~StubDrawOverlayAcquisition() override;

  bool Acquire(const DrawPresentation& presentation) override;
  void Update(const DrawPresentation& presentation) override;
  void Release() override;

  int acquire_count() const { return acquire_count_; }
  int release_count() const { return release_count_; }
  const DrawPresentation& last() const { return last_; }

 private:
  int acquire_count_ = 0;
  int release_count_ = 0;
  DrawPresentation last_;
};

enum class ResumeRoute {
  kResume,
  kContinue,
  kCancel,
};

// A pause answer, before the route is chosen. `answer` is the tagged
// payload the executions API decodes. Cancel is read from it.
struct ResumeRequest {
  std::string execution_id;
  std::string input_type;
  std::string pause_kind;
  std::string pause_state_id;
  std::string plan_id;
  std::string step_id;
  std::string agent_id;
  std::string goal_id;
  std::string cycle_id;
  std::string tab_revision;
  std::optional<base::DictValue> answer;
};

// The same answer with the route the executions API would use.
// `answer` is that payload, unchanged. `loan_scope` is the wheel loan
// requested by a confirmed lesson step, once bound to an active step.
struct ClassifiedResume {
  ResumeRoute route = ResumeRoute::kResume;
  std::string execution_id;
  std::string input_type;
  std::string pause_kind;
  std::string pause_state_id;
  std::string plan_id;
  std::string step_id;
  std::string agent_id;
  std::string goal_id;
  std::string cycle_id;
  std::string tab_revision;
  WheelLoanScope loan_scope = WheelLoanScope::kNone;
  std::optional<base::DictValue> answer;
};

// One Tutor run the Orb chip can draw. Empty strings are absent.
enum class TutorKind {
  kTutor,
  kCopilot,
  kPrepare,
  kTeach,
  kFollow,
  kGuide,
  kStage,
};

struct TutorRun {
  std::string id;
  TutorKind kind = TutorKind::kTutor;
  std::string title;
  std::string started_at;
  std::string chat_session_id;
  std::string stage_id;
  std::string chat_turn_id;
  std::string lesson_id;
  std::string progress;
  bool preparing = false;
};

struct TrackedExecution {
  std::string execution_id;
  std::string prompt;
};

// The executions API and Tutor active/stop. This slice does not call
// the network. A decline leaves the session as it was.
class DrawTutorEngine {
 public:
  virtual ~DrawTutorEngine();

  // On success, `execution_id` is the id the engine assigned.
  virtual bool Start(std::string_view prompt, std::string* execution_id) = 0;
  virtual bool Submit(const ClassifiedResume& resume) = 0;
  // An empty vector is a real answer. False means no answer.
  virtual bool Active(std::vector<TutorRun>* runs) = 0;
  virtual bool Stop(size_t* stopped) = 0;
};

// Declines every call. The shell uses this until the engine client exists.
class DecliningDrawTutorEngine : public DrawTutorEngine {
 public:
  DecliningDrawTutorEngine();
  ~DecliningDrawTutorEngine() override;

  bool Start(std::string_view prompt, std::string* execution_id) override;
  bool Submit(const ClassifiedResume& resume) override;
  bool Active(std::vector<TutorRun>* runs) override;
  bool Stop(size_t* stopped) override;
};

// Browser owner of the draw and Tutor commands (lane U3). UI thread
// only. The page has no JS bridge. The helper's draw lease, blackboard,
// and click-through stay in the helper. This session does not call
// PublishDesktopDutyQueue and it does not hide or expand the HUD.
class DrawTutorSession {
 public:
  // Both pointers are not owned and must outlive this session.
  DrawTutorSession(DrawOverlayAcquisition* acquisition,
                   DrawTutorEngine* engine);
  DrawTutorSession(const DrawTutorSession&) = delete;
  DrawTutorSession& operator=(const DrawTutorSession&) = delete;
  ~DrawTutorSession();

  // May be null. The HUD selection is updated only while it is visible.
  void SetHudSession(HudSession* session);

  // Observes wheel loans granted or revoked by this session. The host
  // wires this to the wheel controller, which keeps the final say on
  // whether the named tab and execution can take the wheel.
  using WheelLoanCallback =
      base::RepeatingCallback<void(const std::optional<WheelLoan>&)>;
  void SetWheelLoanCallback(WheelLoanCallback callback);
  // Observes the active lesson step so the host can enable or disable
  // redacted owner-click capture for the run's Tape.
  using LessonStepCallback =
      base::RepeatingCallback<void(const std::optional<LessonStepTarget>&)>;
  void SetLessonStepCallback(LessonStepCallback callback);
  const std::optional<WheelLoan>& active_wheel_loan() const {
    return wheel_loan_;
  }
  bool WheelLoanCoversStep(std::string_view execution_id,
                           std::string_view lesson_id,
                           std::string_view tab_revision,
                           std::string_view step_id,
                           size_t step_index) const;

  // Queues one shape for TakeDrawShapes. A coordinate space other than
  // "model" or "overlay", when the field is present, is refused. The
  // 513th pending shape is dropped and still returns ok. Nothing is
  // sent to the helper.
  DrawTutorResult OfferDrawShape(base::DictValue shape);
  std::vector<base::DictValue> TakeDrawShapes();

  // Copies the last status. Does not clear it. Empty until the first
  // accepted ShowTutorStatus.
  std::optional<TutorStatus> TakeTutorStatus() const;

  // Replaces the whole control set. A bad rect refuses the call.
  DrawTutorResult SetControlRegions(DrawControls controls);

  // Binds the browser-owned coach card, element highlight, and ghost cursor
  // to one lesson step on an exact tab revision. Emits the three overlay
  // shapes tagged with lesson_id + tab_revision and updates the held window.
  DrawTutorResult ShowLessonStep(LessonStepTarget step);
  // Clears the active step only when both lesson_id and tab_revision match,
  // so a late clear from an older tab cannot erase a newer lesson's overlay.
  DrawTutorResult ClearLessonStep(std::string_view lesson_id,
                                  std::string_view tab_revision);
  void ClearPageLessonStep(const LessonStepTarget& step);
  const std::optional<LessonStepTarget>& active_lesson_step() const {
    return lesson_step_;
  }

  // Coach card actions (design-language.html "Coach card"). Each applies to
  // the active lesson step only and never touches the engine except where
  // noted; a refusal leaves the card as it was.
  //
  // Show me: moves the green cursor to the target, hovers it and pulses
  // once, and never clicks. Queues one `show_me_pulse` overlay shape at the
  // cursor tip and lends the wheel for this one step so the tap-through
  // guard can tell the demonstration apart from the user's wheel. Refused
  // without an active step or when the target is not on the page.
  DrawTutorResult ShowMe();
  // Copilot: do it performs this one step through the normal acting path
  // (SubmitResume) with the same approvals, then advances. The one-step
  // wheel loan is recorded only after the engine accepts, exactly like a
  // confirmed pause answer; on decline the card stays and the caller says
  // why in one line.
  DrawTutorResult CopilotDoStep();
  // Why? expands the why line inline; pressing it again collapses it.
  DrawTutorResult ToggleWhy();
  // Skip step retires the current step's overlay and wheel loan. The next
  // step card arrives on the lesson stream; advancing the lesson state
  // itself is engine-side and stays out of this tree.
  DrawTutorResult SkipLessonStep();
  // Stop lesson retires the step and its loan, then asks the engine to
  // stop. A per-lesson stop is not in this tree; this is the only stop the
  // engine seam has.
  DrawTutorResult StopLesson(size_t* stopped);

  // "working" asks for the draw overlay. A decline clears that ask.
  // "idle" on a held window updates that presentation and does not
  // ask. With no held window, idle only records the status.
  DrawTutorResult ShowTutorStatus(TutorStatus input);

  // The id must already be tracked. Empty is a refusal.
  DrawTutorResult SelectExecution(std::string execution_id);
  // On success, writes the trimmed engine id and tracks that prompt.
  DrawTutorResult StartAutomation(std::string prompt,
                                  std::string* execution_id);
  // Submits a pause answer. A confirmed answer carrying a `scope` of
  // "one_step" or "rest_of_lesson" is refused unless an active lesson
  // step matches `execution_id`, `tab_revision`, and `step_id`. The
  // loan is recorded only after the engine accepts the resume. A cancel
  // revokes the matching loan immediately, even if the engine declines.
  DrawTutorResult SubmitResume(ResumeRequest request);
  DrawTutorResult TutorActive(std::vector<TutorRun>* runs);
  // Stops Tutor and revokes any active wheel loan immediately, even if
  // the engine is unavailable.
  DrawTutorResult StopTutor(size_t* stopped);

  bool window_wanted() const { return window_wanted_; }
  bool window_acquired() const { return window_acquired_; }
  const std::string& selected_execution_id() const {
    return selected_execution_id_;
  }
  const std::vector<TrackedExecution>& tracked() const { return tracked_; }
  const DrawControls& controls() const { return controls_; }
  size_t pending_shapes() const { return pending_.size(); }

 private:
  void Present();
  DrawPresentation Presentation() const;
  bool IsTracked(std::string_view execution_id) const;
  void SetWheelLoan(std::optional<WheelLoan> loan);
  void NotifyLessonStep();

  const raw_ptr<DrawOverlayAcquisition> acquisition_;
  const raw_ptr<DrawTutorEngine> engine_;
  raw_ptr<HudSession> hud_session_;
  bool window_wanted_ = false;
  bool window_acquired_ = false;
  bool has_status_ = false;
  TutorStatus status_;
  DrawControls controls_;
  std::optional<LessonStepTarget> lesson_step_;
  std::optional<WheelLoan> wheel_loan_;
  WheelLoanCallback wheel_loan_callback_;
  LessonStepCallback lesson_step_callback_;
  std::vector<base::DictValue> pending_;
  std::vector<TrackedExecution> tracked_;
  std::string selected_execution_id_;
};

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_DRAW_TUTOR_SESSION_H_
