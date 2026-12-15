// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_TUTOR_COACH_ACTION_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_TUTOR_COACH_ACTION_H_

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

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_TUTOR_COACH_ACTION_H_
