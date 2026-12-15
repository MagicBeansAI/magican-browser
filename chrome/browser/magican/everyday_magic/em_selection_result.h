// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_SELECTION_RESULT_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_SELECTION_RESULT_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ui/gfx/geometry/rect.h"

namespace magican::em {

enum class SelectionPlacement { kChip, kEar };
enum class SelectionStage {
  // Browser-local notices. The engine cannot generate these stages.
  kSelected,
  kQueued,
  kRetired,
  kJudging,
  kRanked,
  kWaitingForConsent,
  kEmpty,
  kOffer,
};

struct MeasurementSource {
  std::string label;
  std::string value;
};

struct SelectionMeasurements {
  std::string selection_sha256;
  int generation;
  MeasurementSource selected;
  MeasurementSource saved;
};

struct SelectionOffer {
  std::string id;
  std::string family;
  std::string line;
  std::string thread_id;
  std::string saved_context;
  double score = 0;
  bool rare = false;
  bool connection_extra = false;
  bool private_offer = false;
  bool card = false;
  SelectionPlacement placement = SelectionPlacement::kChip;
  std::optional<SelectionMeasurements> measurements = std::nullopt;
};

struct SelectionResult {
  std::string moment_id;
  SelectionStage stage = SelectionStage::kEmpty;
  int candidate_count = 0;
  int picked_count = 0;
  std::optional<SelectionOffer> offer;
  std::vector<gfx::Rect> line_rects;
};

bool IsSelectionResultEvent(std::string_view event);

// Projects only the fields needed to display the current selection result.
// A caller still has to match the moment to its current admitted document.
std::optional<SelectionResult> ParseSelectionResult(std::string_view event,
                                                   std::string_view json);

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_SELECTION_RESULT_H_
