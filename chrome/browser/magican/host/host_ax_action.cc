// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_group4.h"

#include <algorithm>

#include "base/strings/string_util.h"

namespace magican::host {

bool IsLegacyAxActionName(std::string_view action) {
  return !action.empty() && action.size() <= 128 &&
         base::IsAsciiAlpha(action.front()) &&
         std::ranges::all_of(action, [](char ch) {
           return base::IsAsciiAlphaNumeric(ch) || ch == '_' || ch == '-';
         });
}

}  // namespace magican::host
