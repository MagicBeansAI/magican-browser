// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/shortcut_suspension.h"

#include <algorithm>

namespace magican::helpers {

ShortcutSuspensions::ShortcutSuspensions() = default;
ShortcutSuspensions::~ShortcutSuspensions() = default;

bool ShortcutSuspensions::Hold(ShortcutDocumentId document) {
  if (document.child_id <= 0) {
    return false;
  }
  if (std::ranges::contains(holders_, document)) {
    return false;
  }
  const bool suspend = holders_.empty();
  holders_.push_back(document);
  return suspend;
}

bool ShortcutSuspensions::Release(ShortcutDocumentId document) {
  const auto held = std::ranges::find(holders_, document);
  if (held == holders_.end()) {
    return false;
  }
  holders_.erase(held);
  return holders_.empty();
}

bool ShortcutSuspensions::suspended() const {
  return !holders_.empty();
}

}  // namespace magican::helpers
