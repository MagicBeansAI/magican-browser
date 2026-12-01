// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/user_input.h"

namespace magican::automation {

bool OpenedByUser(const std::optional<TabInteraction>& last,
                  base::TimeTicks now,
                  base::TimeDelta window) {
  return last && !last->from_debugger && now >= last->at &&
         now - last->at <= window;
}

}  // namespace magican::automation
