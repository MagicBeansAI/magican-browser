// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_REPORT_PROJECTION_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_REPORT_PROJECTION_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace ui {
class AXNode;
}

namespace magican::live_automation {

// Local, bounded facts for the synthetic report page only. No node pointers
// or page strings survive projection. AX IDs never become input handles.
struct ReportProjection {
  struct Row {
    uint64_t report;
    int32_t node;
    bool operator==(const Row&) const = default;
  };

  int32_t field = 0;
  int32_t region = 0;
  uint64_t query_generation = 0;
  uint64_t results_generation = 0;
  bool matches = false;
  bool busy = false;
  bool results_complete = false;
  int32_t focus_id = 0;
  std::array<Row, 64> rows{};
  size_t count = 0;
  bool operator==(const ReportProjection&) const = default;
};

std::optional<ReportProjection> ProjectReports(const ui::AXNode& root);

}  // namespace magican::live_automation

#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_REPORT_PROJECTION_H_
