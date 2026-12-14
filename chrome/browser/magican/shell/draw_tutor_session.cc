// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/draw_tutor_session.h"

#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/strings/string_util.h"

namespace magican::shell {

namespace {

constexpr size_t kMaxPendingShapes = 512;
constexpr size_t kDetailCodePoints = 120;

std::string Trimmed(std::string_view text) {
  return std::string(base::TrimWhitespaceASCII(text, base::TRIM_ALL));
}

size_t Utf8Width(unsigned char lead) {
  if ((lead & 0x80) == 0) {
    return 1;
  }
  if ((lead & 0xE0) == 0xC0) {
    return 2;
  }
  if ((lead & 0xF0) == 0xE0) {
    return 3;
  }
  if ((lead & 0xF8) == 0xF0) {
    return 4;
  }
  return 0;
}

// Keeps at most `max_points` Unicode scalar values. A broken sequence
// ends the text. The cut is on a code-point boundary.
std::string TakeCodePoints(std::string_view text, size_t max_points) {
  size_t bytes = 0;
  size_t points = 0;
  while (points < max_points && bytes < text.size()) {
    const size_t width = Utf8Width(static_cast<unsigned char>(text[bytes]));
    if (width == 0 || bytes + width > text.size()) {
      break;
    }
    bool ok = true;
    for (size_t i = 1; i < width; ++i) {
      const auto next = static_cast<unsigned char>(text[bytes + i]);
      if ((next & 0xC0) != 0x80) {
        ok = false;
        break;
      }
    }
    if (!ok) {
      break;
    }
    bytes += width;
    ++points;
  }
  return std::string(text.substr(0, bytes));
}

bool FiniteRect(const DrawRect& rect) {
  return std::isfinite(rect.x) && std::isfinite(rect.y) &&
         std::isfinite(rect.width) && std::isfinite(rect.height) &&
         rect.width > 0 && rect.height > 0;
}

bool FiniteControls(const DrawControls& controls) {
  const std::optional<DrawRect>* rects[] = {
      &controls.dismiss, &controls.keep_showing, &controls.replay,
      &controls.deeper};
  for (const std::optional<DrawRect>* rect : rects) {
    if (*rect && !FiniteRect(**rect)) {
      return false;
    }
  }
  for (const DrawRect& rect : controls.actions) {
    if (!FiniteRect(rect)) {
      return false;
    }
  }
  return true;
}

bool ValidLessonStep(const LessonStepTarget& step) {
  if (Trimmed(step.lesson_id).empty() ||
      (Trimmed(step.execution_id).empty() &&
       (Trimmed(step.stage_id).empty() ||
        Trimmed(step.step_id).empty())) ||
      Trimmed(step.tab_revision).empty() || step.step_count == 0 ||
      step.step_index < 1 || step.step_index > step.step_count) {
    return false;
  }
  if (step.target_missing) {
    // The recorded element is not on the page: there is nothing to outline
    // or point at, so the rect and cursor stay unused.
    return true;
  }
  return FiniteRect(step.element_rect) && std::isfinite(step.cursor_x) &&
         std::isfinite(step.cursor_y) &&
         step.cursor_x >= step.element_rect.x &&
         step.cursor_x <= step.element_rect.x + step.element_rect.width &&
         step.cursor_y >= step.element_rect.y &&
         step.cursor_y <= step.element_rect.y + step.element_rect.height;
}

base::DictValue RectValue(const DrawRect& rect) {
  return base::DictValue()
      .Set("x", rect.x)
      .Set("y", rect.y)
      .Set("width", rect.width)
      .Set("height", rect.height);
}

void PushClearLessonShape(std::vector<base::DictValue>* pending,
                          const LessonStepTarget& step) {
  if (pending->size() >= kMaxPendingShapes) {
    return;
  }
  pending->push_back(base::DictValue()
                         .Set("type", "clear_lesson_overlay")
                         .Set("coordinate_space", "overlay")
                         .Set("lesson_id", step.lesson_id)
                         .Set("tab_revision", step.tab_revision));
}

bool UsesContinue(std::string_view pause_kind) {
  const std::string kind = base::ToLowerASCII(Trimmed(pause_kind));
  return kind == "maxiterations" || kind == "max_iterations" ||
         kind == "manual";
}

std::string AnswerType(const base::DictValue& answer) {
  const std::string* type = answer.FindString("type");
  if (!type) {
    return std::string();
  }
  return base::ToLowerASCII(Trimmed(*type));
}

ResumeRoute RouteFor(const ResumeRequest& request) {
  if (!UsesContinue(request.pause_kind)) {
    return ResumeRoute::kResume;
  }
  if (!request.answer.has_value()) {
    return ResumeRoute::kContinue;
  }
  const std::string type = AnswerType(*request.answer);
  if (type == "aborted") {
    return ResumeRoute::kCancel;
  }
  if (type != "confirmation") {
    return ResumeRoute::kContinue;
  }
  const std::optional<bool> confirmed = request.answer->FindBool("confirmed");
  if (confirmed.has_value() && !confirmed.value()) {
    return ResumeRoute::kCancel;
  }
  return ResumeRoute::kContinue;
}

WheelLoanScope LoanScopeFor(const ResumeRequest& request) {
  if (!request.answer.has_value() ||
      AnswerType(*request.answer) != "confirmation") {
    return WheelLoanScope::kNone;
  }
  const std::optional<bool> confirmed = request.answer->FindBool("confirmed");
  if (!confirmed.has_value() || !confirmed.value()) {
    return WheelLoanScope::kNone;
  }
  const std::string* scope = request.answer->FindString("scope");
  if (!scope) {
    return WheelLoanScope::kNone;
  }
  const std::string normalized = base::ToLowerASCII(Trimmed(*scope));
  if (normalized == "one_step") {
    return WheelLoanScope::kOneStep;
  }
  if (normalized == "rest_of_lesson") {
    return WheelLoanScope::kRestOfLesson;
  }
  return WheelLoanScope::kNone;
}

bool NormalizeStatus(const TutorStatus& input, TutorStatus* out) {
  const std::string status = base::ToLowerASCII(Trimmed(input.status));
  if (status.empty() || status == "idle") {
    out->status = "idle";
  } else if (status == "working") {
    out->status = "working";
  } else {
    return false;
  }
  out->session_id = Trimmed(input.session_id);
  out->canvas_mode = Trimmed(input.canvas_mode);
  if (!out->canvas_mode.empty() && out->canvas_mode != "screen_overlay" &&
      out->canvas_mode != "blackboard") {
    return false;
  }
  out->rail = Trimmed(input.rail);
  if (!out->rail.empty() && out->rail != "tutor" && out->rail != "copilot" &&
      out->rail != "follow") {
    return false;
  }
  out->detail = TakeCodePoints(Trimmed(input.detail), kDetailCodePoints);
  return true;
}

}  // namespace

DrawOverlayAcquisition::~DrawOverlayAcquisition() = default;

StubDrawOverlayAcquisition::StubDrawOverlayAcquisition() = default;
StubDrawOverlayAcquisition::~StubDrawOverlayAcquisition() = default;

bool StubDrawOverlayAcquisition::Acquire(const DrawPresentation& presentation) {
  ++acquire_count_;
  last_ = presentation;
  return false;
}

void StubDrawOverlayAcquisition::Update(const DrawPresentation&
                                        presentation) {
  last_ = presentation;
}

void StubDrawOverlayAcquisition::Release() {
  ++release_count_;
}

DrawTutorEngine::~DrawTutorEngine() = default;

DecliningDrawTutorEngine::DecliningDrawTutorEngine() = default;
DecliningDrawTutorEngine::~DecliningDrawTutorEngine() = default;

bool DecliningDrawTutorEngine::Start(std::string_view, std::string*) {
  return false;
}

bool DecliningDrawTutorEngine::Submit(const ClassifiedResume&) {
  return false;
}

bool DecliningDrawTutorEngine::Active(std::vector<TutorRun>*) {
  return false;
}

bool DecliningDrawTutorEngine::Stop(size_t*) {
  return false;
}

DrawTutorSession::DrawTutorSession(DrawOverlayAcquisition* acquisition,
                                   DrawTutorEngine* engine)
    : acquisition_(acquisition), engine_(engine) {
  CHECK(acquisition_);
  CHECK(engine_);
}

DrawTutorSession::~DrawTutorSession() {
  SetWheelLoan(std::nullopt);
  NotifyLessonStep();
  // Release only a window this session holds. A decline is not one.
  if (!window_acquired_) {
    return;
  }
  window_wanted_ = false;
  window_acquired_ = false;
  acquisition_->Release();
}

void DrawTutorSession::SetHudSession(HudSession* session) {
  hud_session_ = session;
}

void DrawTutorSession::SetWheelLoanCallback(WheelLoanCallback callback) {
  wheel_loan_callback_ = std::move(callback);
}

void DrawTutorSession::SetLessonStepCallback(LessonStepCallback callback) {
  lesson_step_callback_ = std::move(callback);
}

void DrawTutorSession::NotifyLessonStep() {
  if (lesson_step_callback_) {
    lesson_step_callback_.Run(lesson_step_);
  }
}

void DrawTutorSession::SetWheelLoan(std::optional<WheelLoan> loan) {
  if (loan == wheel_loan_) {
    return;
  }
  wheel_loan_ = std::move(loan);
  if (wheel_loan_callback_) {
    wheel_loan_callback_.Run(wheel_loan_);
  }
}

bool DrawTutorSession::WheelLoanCoversStep(
    std::string_view execution_id,
    std::string_view lesson_id,
    std::string_view tab_revision,
    std::string_view step_id,
    size_t step_index) const {
  if (!wheel_loan_ || !lesson_step_ ||
      wheel_loan_->execution_id != Trimmed(execution_id) ||
      wheel_loan_->lesson_id != Trimmed(lesson_id) ||
      wheel_loan_->tab_revision != Trimmed(tab_revision) ||
      lesson_step_->execution_id != Trimmed(execution_id) ||
      lesson_step_->lesson_id != Trimmed(lesson_id) ||
      lesson_step_->tab_revision != Trimmed(tab_revision) ||
      lesson_step_->step_id != Trimmed(step_id) ||
      lesson_step_->step_index != step_index) {
    return false;
  }
  return wheel_loan_->scope == WheelLoanScope::kRestOfLesson ||
         (wheel_loan_->step_id == Trimmed(step_id) &&
          wheel_loan_->granted_at_step == step_index);
}

DrawPresentation DrawTutorSession::Presentation() const {
  DrawPresentation presentation;
  presentation.visible = true;
  presentation.blackboard = status_.canvas_mode == "blackboard";
  presentation.status = status_.status;
  presentation.session_id = status_.session_id;
  presentation.canvas_mode = status_.canvas_mode;
  presentation.rail = status_.rail;
  presentation.detail = status_.detail;
  presentation.selected_execution_id = selected_execution_id_;
  presentation.controls = controls_;
  presentation.lesson_step = lesson_step_;
  return presentation;
}

void DrawTutorSession::Present() {
  if (!window_wanted_) {
    return;
  }
  const bool acquired = acquisition_->Acquire(Presentation());
  if (acquired) {
    window_acquired_ = true;
    return;
  }
  // A first decline is not a held window. A window already held stays.
  if (!window_acquired_) {
    window_wanted_ = false;
  }
}

bool DrawTutorSession::IsTracked(std::string_view execution_id) const {
  for (const TrackedExecution& execution : tracked_) {
    if (execution.execution_id == execution_id) {
      return true;
    }
  }
  return false;
}

DrawTutorResult DrawTutorSession::OfferDrawShape(base::DictValue shape) {
  if (const std::string* space = shape.FindString("coordinate_space")) {
    if (*space != "model" && *space != "overlay") {
      return DrawTutorResult::kRefused;
    }
  } else if (shape.contains("coordinate_space")) {
    return DrawTutorResult::kRefused;
  }
  if (pending_.size() >= kMaxPendingShapes) {
    return DrawTutorResult::kOk;
  }
  pending_.push_back(std::move(shape));
  return DrawTutorResult::kOk;
}

std::vector<base::DictValue> DrawTutorSession::TakeDrawShapes() {
  std::vector<base::DictValue> taken;
  taken.swap(pending_);
  return taken;
}

std::optional<TutorStatus> DrawTutorSession::TakeTutorStatus() const {
  if (!has_status_) {
    return std::nullopt;
  }
  return status_;
}

DrawTutorResult DrawTutorSession::SetControlRegions(DrawControls controls) {
  if (!FiniteControls(controls)) {
    return DrawTutorResult::kRefused;
  }
  controls_ = std::move(controls);
  Present();
  return DrawTutorResult::kOk;
}

DrawTutorResult DrawTutorSession::ShowTutorStatus(TutorStatus input) {
  TutorStatus next;
  if (!NormalizeStatus(input, &next)) {
    return DrawTutorResult::kRefused;
  }
  status_ = std::move(next);
  has_status_ = true;
  // Idle does not show a window. A window already held receives the
  // new status on the presentation it has, without the lesson overlay.
  if (status_.status != "working") {
    if (lesson_step_) {
      PushClearLessonShape(&pending_, *lesson_step_);
      lesson_step_.reset();
      NotifyLessonStep();
    }
    SetWheelLoan(std::nullopt);
    if (window_acquired_) {
      acquisition_->Update(Presentation());
    }
    return DrawTutorResult::kOk;
  }
  window_wanted_ = true;
  Present();
  return DrawTutorResult::kOk;
}

DrawTutorResult DrawTutorSession::ShowLessonStep(LessonStepTarget step) {
  if (!ValidLessonStep(step)) {
    return DrawTutorResult::kRefused;
  }
  step.lesson_id = Trimmed(step.lesson_id);
  step.execution_id = Trimmed(step.execution_id);
  step.tab_revision = Trimmed(step.tab_revision);
  step.step_id = Trimmed(step.step_id);
  step.title = TakeCodePoints(Trimmed(step.title), kDetailCodePoints);
  step.instruction = TakeCodePoints(Trimmed(step.instruction), 400);
  step.why = TakeCodePoints(Trimmed(step.why), kDetailCodePoints);
  step.target_name =
      TakeCodePoints(Trimmed(step.target_name), kDetailCodePoints);
  if (lesson_step_) {
    if (*lesson_step_ == step) {
      return DrawTutorResult::kOk;
    }
    if (!lesson_step_->execution_id.empty()) {
      PushClearLessonShape(&pending_, *lesson_step_);
    }
  }
  if (wheel_loan_ &&
      (wheel_loan_->execution_id != step.execution_id ||
       wheel_loan_->lesson_id != step.lesson_id ||
       wheel_loan_->tab_revision != step.tab_revision ||
       (wheel_loan_->scope == WheelLoanScope::kOneStep &&
        (wheel_loan_->granted_at_step != step.step_index ||
         wheel_loan_->step_id != step.step_id)))) {
    SetWheelLoan(std::nullopt);
  }
  const size_t shape_count = step.target_missing ? 1 : 3;
  if (!step.execution_id.empty() &&
      pending_.size() + shape_count <= kMaxPendingShapes) {
    const std::string progress = "step " + std::to_string(step.step_index) +
                                 " of " + std::to_string(step.step_count);
    if (!step.target_missing) {
      pending_.push_back(base::DictValue()
                             .Set("type", "element_highlight")
                             .Set("coordinate_space", "overlay")
                             .Set("lesson_id", step.lesson_id)
                             .Set("tab_revision", step.tab_revision)
                             .Set("rect", RectValue(step.element_rect)));
      pending_.push_back(base::DictValue()
                             .Set("type", "ghost_cursor")
                             .Set("coordinate_space", "overlay")
                             .Set("lesson_id", step.lesson_id)
                             .Set("tab_revision", step.tab_revision)
                             .Set("x", step.cursor_x)
                             .Set("y", step.cursor_y)
                             .Set("step_index",
                                  static_cast<int>(step.step_index))
                             .Set("step_count",
                                  static_cast<int>(step.step_count)));
    }
    base::DictValue card;
    card.Set("type", "coach_card")
        .Set("coordinate_space", "overlay")
        .Set("lesson_id", step.lesson_id)
        .Set("tab_revision", step.tab_revision)
        .Set("title", step.title)
        .Set("body", step.instruction)
        .Set("progress", progress)
        .Set("why", step.why)
        .Set("why_expanded", step.why_expanded)
        .Set("name", step.target_name);
    if (step.target_missing) {
      // No anchor: the painters pin the card to the top of the page area.
      card.Set("missing", true);
    } else {
      card.Set("anchor", RectValue(step.element_rect));
    }
    pending_.push_back(std::move(card));
  }
  lesson_step_ = std::move(step);
  NotifyLessonStep();
  if (window_acquired_) {
    acquisition_->Update(Presentation());
  } else {
    window_wanted_ = true;
    Present();
  }
  return DrawTutorResult::kOk;
}

DrawTutorResult DrawTutorSession::ClearLessonStep(
    std::string_view lesson_id,
    std::string_view tab_revision) {
  if (!lesson_step_ || lesson_step_->lesson_id != Trimmed(lesson_id) ||
      lesson_step_->tab_revision != Trimmed(tab_revision)) {
    return DrawTutorResult::kRefused;
  }
  if (!lesson_step_->execution_id.empty()) {
    PushClearLessonShape(&pending_, *lesson_step_);
  }
  lesson_step_.reset();
  SetWheelLoan(std::nullopt);
  NotifyLessonStep();
  if (window_acquired_) {
    acquisition_->Update(Presentation());
  }
  return DrawTutorResult::kOk;
}

void DrawTutorSession::ClearPageLessonStep(const LessonStepTarget& step) {
  if (lesson_step_ && !step.stage_id.empty() &&
      lesson_step_->stage_id == step.stage_id &&
      lesson_step_->step_id == step.step_id) {
    ClearLessonStep(step.lesson_id, step.tab_revision);
  }
}

DrawTutorResult DrawTutorSession::ShowMe() {
  if (!lesson_step_ || lesson_step_->target_missing) {
    return DrawTutorResult::kRefused;
  }
  if (pending_.size() < kMaxPendingShapes) {
    // The draw surface renders the glide to the target, the hover and the
    // single pulse from this shape. It never clicks.
    pending_.push_back(base::DictValue()
                           .Set("type", "show_me_pulse")
                           .Set("coordinate_space", "overlay")
                           .Set("lesson_id", lesson_step_->lesson_id)
                           .Set("tab_revision", lesson_step_->tab_revision)
                           .Set("x", lesson_step_->cursor_x)
                           .Set("y", lesson_step_->cursor_y));
  }
  SetWheelLoan(WheelLoan{lesson_step_->lesson_id, lesson_step_->tab_revision,
                         lesson_step_->execution_id, lesson_step_->step_id,
                         WheelLoanScope::kOneStep, lesson_step_->step_index});
  return DrawTutorResult::kOk;
}

DrawTutorResult DrawTutorSession::CopilotDoStep() {
  if (!lesson_step_) {
    return DrawTutorResult::kRefused;
  }
  // The normal acting path, with the same approvals as a confirmed pause
  // answer: the loan lands only if the engine accepts the resume.
  ResumeRequest request;
  request.execution_id = lesson_step_->execution_id;
  request.input_type = "lesson_step";
  request.step_id = lesson_step_->step_id;
  request.tab_revision = lesson_step_->tab_revision;
  base::DictValue answer = Answer("confirmation");
  answer.Set("confirmed", true);
  answer.Set("scope", "one_step");
  request.answer = std::move(answer);
  return SubmitResume(std::move(request));
}

DrawTutorResult DrawTutorSession::ToggleWhy() {
  if (!lesson_step_) {
    return DrawTutorResult::kRefused;
  }
  lesson_step_->why_expanded = !lesson_step_->why_expanded;
  if (window_acquired_) {
    acquisition_->Update(Presentation());
  }
  return DrawTutorResult::kOk;
}

DrawTutorResult DrawTutorSession::SkipLessonStep() {
  if (!lesson_step_) {
    return DrawTutorResult::kRefused;
  }
  return ClearLessonStep(lesson_step_->lesson_id, lesson_step_->tab_revision);
}

DrawTutorResult DrawTutorSession::StopLesson(size_t* stopped) {
  CHECK(stopped);
  if (!lesson_step_) {
    return DrawTutorResult::kRefused;
  }
  const DrawTutorResult cleared =
      ClearLessonStep(lesson_step_->lesson_id, lesson_step_->tab_revision);
  if (cleared != DrawTutorResult::kOk) {
    return cleared;
  }
  return StopTutor(stopped);
}

DrawTutorResult DrawTutorSession::SelectExecution(std::string execution_id) {
  execution_id = Trimmed(execution_id);
  if (execution_id.empty() || !IsTracked(execution_id)) {
    return DrawTutorResult::kRefused;
  }
  if (hud_session_ && hud_session_->state().visible) {
    const HudResult gate =
        hud_session_->SelectExecution(HudScope::Desktop(), execution_id);
    if (gate == HudResult::kScopeMismatch) {
      return DrawTutorResult::kScopeMismatch;
    }
    if (gate != HudResult::kOk) {
      return DrawTutorResult::kRefused;
    }
  }
  selected_execution_id_ = std::move(execution_id);
  Present();
  return DrawTutorResult::kOk;
}

DrawTutorResult DrawTutorSession::StartAutomation(std::string prompt,
                                                  std::string* execution_id) {
  CHECK(execution_id);
  prompt = Trimmed(prompt);
  if (prompt.empty()) {
    return DrawTutorResult::kRefused;
  }
  std::string id;
  if (!engine_->Start(prompt, &id)) {
    return DrawTutorResult::kUnavailable;
  }
  id = Trimmed(id);
  if (id.empty()) {
    return DrawTutorResult::kUnavailable;
  }
  std::vector<TrackedExecution> kept;
  kept.reserve(tracked_.size());
  for (TrackedExecution& execution : tracked_) {
    if (execution.execution_id != id) {
      kept.push_back(std::move(execution));
    }
  }
  TrackedExecution created;
  created.execution_id = id;
  created.prompt = prompt;
  kept.insert(kept.begin(), std::move(created));
  tracked_ = std::move(kept);
  selected_execution_id_ = id;
  if (hud_session_ && hud_session_->state().visible) {
    // A HUD refusal does not drop the execution the engine already made.
    hud_session_->SelectExecution(HudScope::Desktop(), id);
  }
  Present();
  *execution_id = std::move(id);
  return DrawTutorResult::kOk;
}

DrawTutorResult DrawTutorSession::SubmitResume(ResumeRequest request) {
  request.execution_id = Trimmed(request.execution_id);
  request.input_type = Trimmed(request.input_type);
  request.tab_revision = Trimmed(request.tab_revision);
  if (request.execution_id.empty() || request.input_type.empty()) {
    return DrawTutorResult::kRefused;
  }
  ClassifiedResume resume;
  resume.route = RouteFor(request);
  if (resume.route == ResumeRoute::kCancel && wheel_loan_ &&
      wheel_loan_->execution_id == request.execution_id) {
    SetWheelLoan(std::nullopt);
  }
  resume.loan_scope = LoanScopeFor(request);
  if (resume.loan_scope != WheelLoanScope::kNone) {
    if (!lesson_step_ || request.tab_revision.empty() ||
        request.execution_id != lesson_step_->execution_id ||
        request.tab_revision != lesson_step_->tab_revision ||
        Trimmed(request.step_id).empty() ||
        Trimmed(request.step_id) != lesson_step_->step_id) {
      return DrawTutorResult::kRefused;
    }
  }
  resume.execution_id = std::move(request.execution_id);
  resume.input_type = std::move(request.input_type);
  resume.pause_kind = Trimmed(request.pause_kind);
  resume.pause_state_id = Trimmed(request.pause_state_id);
  resume.plan_id = Trimmed(request.plan_id);
  resume.step_id = Trimmed(request.step_id);
  resume.agent_id = Trimmed(request.agent_id);
  resume.goal_id = Trimmed(request.goal_id);
  resume.cycle_id = Trimmed(request.cycle_id);
  resume.tab_revision = std::move(request.tab_revision);
  resume.answer = std::move(request.answer);
  if (!engine_->Submit(resume)) {
    return DrawTutorResult::kUnavailable;
  }
  if (resume.loan_scope != WheelLoanScope::kNone) {
    SetWheelLoan(WheelLoan{lesson_step_->lesson_id,
                           lesson_step_->tab_revision, resume.execution_id,
                           lesson_step_->step_id, resume.loan_scope,
                           lesson_step_->step_index});
  }
  return DrawTutorResult::kOk;
}

DrawTutorResult DrawTutorSession::TutorActive(std::vector<TutorRun>* runs) {
  CHECK(runs);
  std::vector<TutorRun> got;
  if (!engine_->Active(&got)) {
    return DrawTutorResult::kUnavailable;
  }
  *runs = std::move(got);
  return DrawTutorResult::kOk;
}

DrawTutorResult DrawTutorSession::StopTutor(size_t* stopped) {
  CHECK(stopped);
  SetWheelLoan(std::nullopt);
  size_t count = 0;
  if (!engine_->Stop(&count)) {
    return DrawTutorResult::kUnavailable;
  }
  *stopped = count;
  return DrawTutorResult::kOk;
}

}  // namespace magican::shell
