// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/catalog_projection.h"

#include <cstddef>
#include <cstdint>
#include <vector>

#include "testing/gtest/include/gtest/gtest.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/accessibility/ax_tree.h"
#include "ui/accessibility/ax_tree_update.h"

namespace magican::live_automation {
namespace {

enum class FixtureState { kSearch, kPending, kResults, kPanel, kDetail };

ui::AXTreeUpdate Catalog(FixtureState state, size_t matching_results = 1) {
  ui::AXTreeUpdate update;
  update.root_id = 1;
  update.has_tree_data = true;
  update.tree_data.focus_id = state == FixtureState::kResults ? 5 : 2;

  if (state == FixtureState::kDetail) {
    update.nodes.resize(2);
    auto& root = update.nodes[0];
    root.id = 1;
    root.role = ax::mojom::Role::kRootWebArea;
    root.child_ids = {2};
    auto& heading = update.nodes[1];
    heading.id = 2;
    heading.role = ax::mojom::Role::kHeading;
    heading.SetName("Atlas notebook");
    return update;
  }

  const bool exact_query = state != FixtureState::kSearch;
  const bool panel_open = state == FixtureState::kPanel;
  const size_t button_count = state == FixtureState::kResults
                                  ? matching_results
                                  : (panel_open ? 1u : 0u);
  update.nodes.resize(panel_open ? 7 : 4 + button_count);
  auto& root = update.nodes[0];
  root.id = 1;
  root.role = ax::mojom::Role::kRootWebArea;
  root.child_ids = panel_open ? std::vector<int32_t>{2, 3, 6}
                              : std::vector<int32_t>{2, 3, 4};

  auto& field = update.nodes[1];
  field.id = 2;
  field.role = ax::mojom::Role::kTextField;
  field.SetName("Search the catalog");
  field.SetValue(exact_query ? "Atlas" : "Stationery");
  field.AddState(ax::mojom::State::kFocusable);

  auto& region = update.nodes[2];
  region.id = 3;
  region.role = ax::mojom::Role::kRegion;
  region.SetName("Catalog results");
  if (state == FixtureState::kPending) {
    region.AddBoolAttribute(ax::mojom::BoolAttribute::kBusy, true);
  }

  if (panel_open) {
    region.child_ids = {5};
    auto& result = update.nodes[3];
    result.id = 5;
    result.role = ax::mojom::Role::kButton;
    result.SetName("Atlas notebook");
    result.AddState(ax::mojom::State::kFocusable);
  } else if (state == FixtureState::kResults) {
    region.child_ids = {};
    for (size_t i = 0; i < matching_results; ++i) {
      const int32_t id = static_cast<int32_t>(5 + i);
      region.child_ids.push_back(id);
      auto& button = update.nodes[static_cast<size_t>(id - 1)];
      button.id = id;
      button.role = ax::mojom::Role::kButton;
      button.SetName("Atlas notebook");
      button.AddState(ax::mojom::State::kFocusable);
    }
  }

  if (panel_open) {
    auto& dialog = update.nodes[4];
    dialog.id = 6;
    dialog.role = ax::mojom::Role::kDialog;
    dialog.SetName("Atlas notebook preview");
    dialog.child_ids = {4, 7};
    auto& heading = update.nodes[5];
    heading.id = 4;
    heading.role = ax::mojom::Role::kHeading;
    heading.SetName("Atlas notebook");
    auto& action = update.nodes[6];
    action.id = 7;
    action.role = ax::mojom::Role::kButton;
    action.SetName("View details");
    action.AddState(ax::mojom::State::kFocusable);
  } else {
    // Empty ordinary content keeps the root shape stable across phases.
    auto& content = update.nodes[3];
    content.id = 4;
    content.role = ax::mojom::Role::kStaticText;
    content.SetName("Catalog");
  }
  return update;
}

TEST(CatalogProjectionTest, ReportsSearchAndPendingAsSeparatePhases) {
  ui::AXTree search_tree(Catalog(FixtureState::kSearch));
  const auto search = ProjectCatalog(*search_tree.root());
  ASSERT_TRUE(search);
  EXPECT_EQ(search->phase, CatalogProjection::Phase::kSearch);
  EXPECT_FALSE(search->query_is_atlas);
  EXPECT_TRUE(search->query_is_stationery);
  EXPECT_EQ(search->field, 2);

  ui::AXTree pending_tree(Catalog(FixtureState::kPending));
  const auto pending = ProjectCatalog(*pending_tree.root());
  ASSERT_TRUE(pending);
  EXPECT_EQ(pending->phase, CatalogProjection::Phase::kPending);
  EXPECT_TRUE(pending->query_is_atlas);
  EXPECT_TRUE(pending->busy);
  EXPECT_FALSE(pending->results_complete);
  EXPECT_EQ(pending->target, 0);
}

TEST(CatalogProjectionTest, ResolvesOneResultAndAnAlreadyOpenPanel) {
  ui::AXTree results_tree(Catalog(FixtureState::kResults));
  const auto results = ProjectCatalog(*results_tree.root());
  ASSERT_TRUE(results);
  EXPECT_EQ(results->phase, CatalogProjection::Phase::kResults);
  EXPECT_EQ(results->target, 5);
  EXPECT_TRUE(results->results_complete);

  ui::AXTree panel_tree(Catalog(FixtureState::kPanel));
  const auto panel = ProjectCatalog(*panel_tree.root());
  ASSERT_TRUE(panel);
  EXPECT_EQ(panel->phase, CatalogProjection::Phase::kPanel);
  EXPECT_EQ(panel->target, 7);
  EXPECT_TRUE(panel->query_is_atlas);
  EXPECT_TRUE(panel->heading_is_atlas_notebook);
  EXPECT_EQ(panel->heading, 4);
}

TEST(CatalogProjectionTest, DuplicateResultsAreAmbiguousAndHaveNoTarget) {
  ui::AXTree tree(Catalog(FixtureState::kResults, 2));
  const auto facts = ProjectCatalog(*tree.root());
  ASSERT_TRUE(facts);
  EXPECT_EQ(facts->phase, CatalogProjection::Phase::kAmbiguous);
  EXPECT_EQ(facts->target, 0);
}

TEST(CatalogProjectionTest, WalksThroughIgnoredWrappersToVisibleControls) {
  auto update = Catalog(FixtureState::kResults);
  update.nodes[2].child_ids = {6};
  ui::AXNodeData wrapper;
  wrapper.id = 6;
  wrapper.role = ax::mojom::Role::kGenericContainer;
  wrapper.AddState(ax::mojom::State::kIgnored);
  wrapper.child_ids = {5};
  update.nodes.insert(update.nodes.begin() + 3, wrapper);
  ui::AXTree tree(update);
  const auto facts = ProjectCatalog(*tree.root());
  ASSERT_TRUE(facts);
  EXPECT_EQ(facts->phase, CatalogProjection::Phase::kResults);
  EXPECT_EQ(facts->target, 5);
}

TEST(CatalogProjectionTest, AcceptsOnlyTheUniqueDetailHeading) {
  ui::AXTree tree(Catalog(FixtureState::kDetail));
  const auto facts = ProjectCatalog(*tree.root());
  ASSERT_TRUE(facts);
  EXPECT_EQ(facts->phase, CatalogProjection::Phase::kDetail);
  EXPECT_TRUE(facts->heading_is_atlas_notebook);
  EXPECT_EQ(facts->heading, 2);
  EXPECT_EQ(facts->target, 0);
}

TEST(CatalogProjectionTest, ProtectedSearchFieldIsRejected) {
  auto update = Catalog(FixtureState::kResults);
  update.nodes[1].AddState(ax::mojom::State::kProtected);
  ui::AXTree tree(update);
  EXPECT_FALSE(ProjectCatalog(*tree.root()));
}

TEST(CatalogProjectionTest, BusyInitialQueryIsRejected) {
  auto update = Catalog(FixtureState::kSearch);
  update.nodes[2].AddBoolAttribute(ax::mojom::BoolAttribute::kBusy, true);
  ui::AXTree tree(update);
  EXPECT_FALSE(ProjectCatalog(*tree.root()));
}

TEST(CatalogProjectionTest, BusyPanelIsRejected) {
  auto update = Catalog(FixtureState::kPanel);
  update.nodes[2].AddBoolAttribute(ax::mojom::BoolAttribute::kBusy, true);
  ui::AXTree tree(update);
  EXPECT_FALSE(ProjectCatalog(*tree.root()));
}

TEST(CatalogProjectionTest, UnrecognizedQueryIsRejected) {
  auto update = Catalog(FixtureState::kSearch);
  update.nodes[1].SetValue("Atlas notebook");
  ui::AXTree tree(update);
  EXPECT_FALSE(ProjectCatalog(*tree.root()));
}

}  // namespace
}  // namespace magican::live_automation
