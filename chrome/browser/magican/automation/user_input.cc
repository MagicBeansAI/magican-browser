// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/user_input.h"

namespace magican::automation {

void RecordInteraction(TabInteraction& record,
                       bool activating,
                       bool from_debugger,
                       base::TimeTicks now) {
  if (activating && !from_debugger) {
    record.last_user_input = now;
  }
}

bool OpenedByUser(const TabInteraction& record,
                  base::TimeTicks now,
                  base::TimeDelta window) {
  return record.last_user_input && now >= *record.last_user_input &&
         now - *record.last_user_input <= window;
}

}  // namespace magican::automation
