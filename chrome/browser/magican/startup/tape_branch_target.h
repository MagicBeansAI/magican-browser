// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_TAPE_BRANCH_TARGET_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_TAPE_BRANCH_TARGET_H_

#include <string>
#include <string_view>

#include "base/strings/strcat.h"
#include "base/strings/string_util.h"

namespace magican::startup {

inline bool IsTapeBranchId(std::string_view id) {
  return !id.empty() && id.size() <= 256 &&
         base::IsAsciiAlphaNumeric(id.front()) &&
         base::ContainsOnlyChars(id,
                                 "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRS"
                                 "TUVWXYZ0123456789-_");
}

inline std::string TapeBranchPath(std::string_view execution,
                                  std::string_view observation) {
  if (!IsTapeBranchId(execution) || !IsTapeBranchId(observation)) {
    return {};
  }
  return base::StrCat({"/api/magician/v3/executions/", execution, "/tape/",
                       observation, "/branch"});
}

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_TAPE_BRANCH_TARGET_H_
