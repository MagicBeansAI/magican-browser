// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_CATALOG_PROJECTION_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_CATALOG_PROJECTION_H_

#include <cstdint>
#include <optional>

namespace ui {
class AXNode;
}

namespace magican::live_automation {

// Bounded observations for the isolated catalog fixture. No page strings or
// node pointers survive projection. AX IDs are observations, never handles.
struct CatalogProjection {
  enum class Phase {
    kSearch,
    kPending,
    kResults,
    kPanel,
    kDetail,
    kAmbiguous,
  };

  Phase phase = Phase::kSearch;
  int32_t field = 0;
  int32_t target = 0;
  int32_t region = 0;
  int32_t heading = 0;
  int32_t focus_id = 0;
  bool query_is_stationery = false;
  bool query_is_atlas = false;
  bool heading_is_atlas_notebook = false;
  bool busy = false;
  bool results_complete = false;
  bool operator==(const CatalogProjection&) const = default;
};

// Returns nullopt for malformed or over-budget trees. Duplicate actionable
// evidence is represented as kAmbiguous with target == 0.
std::optional<CatalogProjection> ProjectCatalog(const ui::AXNode& root);

}  // namespace magican::live_automation

#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_CATALOG_PROJECTION_H_
