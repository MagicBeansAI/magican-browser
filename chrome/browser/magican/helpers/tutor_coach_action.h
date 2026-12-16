// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_TUTOR_COACH_ACTION_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_TUTOR_COACH_ACTION_H_

#include <optional>
#include <string>
#include <utility>

#include "base/functional/callback.h"
#include "base/no_destructor.h"
#include "base/values.h"

namespace magican::helpers {

using TutorCoachActionHandler =
    base::RepeatingCallback<void(const base::DictValue& payload)>;

inline TutorCoachActionHandler& TutorCoachActionHandlerSlot() {
  static base::NoDestructor<TutorCoachActionHandler> instance;
  return *instance;
}

inline void SetTutorCoachActionHandler(TutorCoachActionHandler handler) {
  TutorCoachActionHandlerSlot() = std::move(handler);
}

inline void DispatchTutorCoachAction(const base::DictValue& payload) {
  const auto& handler = TutorCoachActionHandlerSlot();
  if (handler) {
    handler.Run(payload);
  }
}

// True only when `action` names the exact lesson, tab revision, presentation
// generation, and (for skip) step currently presented to the owner.
inline bool CoachActionAdmitsCurrentStep(const base::DictValue& current_step,
                                         const base::DictValue& action) {
  const std::string* lesson = current_step.FindString("lessonId");
  const std::string* tab_revision = current_step.FindString("tabRevision");
  const std::string* step = current_step.FindString("stepId");
  const std::optional<double> generation =
      current_step.FindDouble("presentationGeneration");
  const std::string* action_lesson = action.FindString("lesson_id");
  const std::string* action_revision = action.FindString("tab_revision");
  const std::string* action_step = action.FindString("step_id");
  const std::string* action_stage = action.FindString("stage_id");
  const std::optional<double> action_generation =
      action.FindDouble("presentation_generation");
  return lesson && tab_revision && generation && action_lesson &&
         action_revision && action_generation &&
         *lesson == *action_lesson && *tab_revision == *action_revision &&
         *generation == *action_generation &&
         (!action_step || (step && *step == *action_step)) &&
         (!action_stage || (current_step.FindString("stageId") &&
                            *current_step.FindString("stageId") ==
                                *action_stage));
}

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_TUTOR_COACH_ACTION_H_
