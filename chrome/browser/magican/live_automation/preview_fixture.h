// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_PREVIEW_FIXTURE_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_PREVIEW_FIXTURE_H_

#include <chrono>

#include "chrome/browser/magican/live_automation/decision_preview.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::live_automation::test {

// One synthetic document. Tests explicitly deliver all observations and
// host callbacks. There is no live clock or browser dependency.
class PreviewFixture : public testing::Test {
 protected:
  using Result = DecisionPreview::Result;
  static constexpr DecisionPreview::Scope kScope{{7, 11}, 12, 13, 14, 15, 16,
                                                  17, 18};
  static constexpr DecisionPreview::TimePoint kNow{};
  static constexpr auto kEnd = kNow + std::chrono::seconds(1);

  void Observe(uint64_t revision) {
    const auto read = preview.TakeRead(kScope, kNow);
    ASSERT_TRUE(read);
    preview.OnObservation(kScope, kNow, *read,
                          {.revision = revision,
                           .field_binding_id = 21,
                           .query_generation = 1,
                           .query_matches = false});
  }

  void Results(uint64_t revision, uint64_t binding) {
    const auto read = preview.TakeRead(kScope, kNow);
    ASSERT_TRUE(read);
    const ReportRow rows[] = {{3, 30}, {4, binding}};
    preview.OnObservation(kScope, kNow, *read,
                          {.revision = revision,
                           .query_generation = 2,
                           .query_matches = true,
                           .results_complete = true,
                           .rows = rows});
  }

  DecisionPreview preview{kScope, 4, kEnd};
};

}  // namespace magican::live_automation::test

#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_PREVIEW_FIXTURE_H_
