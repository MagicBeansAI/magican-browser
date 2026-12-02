// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_COMMON_CONTEXTUAL_ASSIST_TARGET_H_
#define CHROME_BROWSER_MAGICAN_COMMON_CONTEXTUAL_ASSIST_TARGET_H_

#include <string>

namespace magican {

// An explicit capture target resolved by the contextual-assist probe.
struct ContextualAssistCaptureTarget {
  int tab_id;
  std::string document_id;
  std::string document_origin;
  std::string browser;
};

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_COMMON_CONTEXTUAL_ASSIST_TARGET_H_
