// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/report_projection.h"

#include "testing/gtest/include/gtest/gtest.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/accessibility/ax_tree.h"
#include "ui/accessibility/ax_tree_update.h"

namespace magican::live_automation {
namespace {

ui::AXTreeUpdate Reports() {
  ui::AXTreeUpdate update;
  update.root_id = 1;
  update.has_tree_data = true;
  update.tree_data.focus_id = 4;
  update.nodes.resize(5);
  auto& root = update.nodes[0];
  root.id = 1;
  root.role = ax::mojom::Role::kRootWebArea;
  root.child_ids = {2, 3, 5};
  auto& field = update.nodes[1];
  field.id = 2;
  field.role = ax::mojom::Role::kSearchBox;
  field.SetName("Find a report");
  field.SetValue("Q4");
  field.AddStringAttribute(ax::mojom::StringAttribute::kDescription,
                           "Query generation 1");
  field.AddState(ax::mojom::State::kFocusable);
  auto& region = update.nodes[2];
  region.id = 3;
  region.role = ax::mojom::Role::kRegion;
  region.SetName("Results generation 1 complete");
  region.child_ids = {4};
  auto& button = update.nodes[3];
  button.id = 4;
  button.role = ax::mojom::Role::kButton;
  button.AddState(ax::mojom::State::kFocusable);
  button.SetName("Open Q4 report 4");
  auto& unrelated = update.nodes[4];
  unrelated.id = 5;
  unrelated.role = ax::mojom::Role::kStaticText;
  unrelated.SetName("Notifications 0");
  return update;
}

TEST(ReportProjectionTest, ReadsOnlyBoundedFixtureFacts) {
  ui::AXTree tree(Reports());
  const auto facts = ProjectReports(*tree.root());
  ASSERT_TRUE(facts);
  EXPECT_TRUE(facts->matches);
  EXPECT_FALSE(facts->busy);
  EXPECT_TRUE(facts->results_complete);
  EXPECT_EQ(facts->query_generation, 1u);
  EXPECT_EQ(facts->results_generation, 1u);
  EXPECT_EQ(facts->focus_id, 4);
  ASSERT_EQ(facts->count, 1u);
  EXPECT_EQ(facts->rows[0].report, 4u);
  EXPECT_EQ(facts->rows[0].node, 4);
}

TEST(ReportProjectionTest, WithholdsProtectedAndUnrecognizedControls) {
  auto update = Reports();
  update.nodes[1].AddState(ax::mojom::State::kProtected);
  ui::AXTree secret(update);
  EXPECT_FALSE(ProjectReports(*secret.root()));
  update = Reports();
  update.nodes[3].SetName("Unrecognized control");
  ui::AXTree unknown(update);
  EXPECT_FALSE(ProjectReports(*unknown.root()));
}

TEST(ReportProjectionTest, BusyGroupCannotClaimCompleteness) {
  auto update = Reports();
  update.nodes[2].AddBoolAttribute(ax::mojom::BoolAttribute::kBusy, true);
  ui::AXTree tree(update);
  const auto facts = ProjectReports(*tree.root());
  ASSERT_TRUE(facts);
  EXPECT_TRUE(facts->busy);
  EXPECT_FALSE(facts->results_complete);
}

TEST(ReportProjectionTest, StaleResultGenerationCannotClaimCompleteness) {
  auto update = Reports();
  update.nodes[1].AddStringAttribute(
      ax::mojom::StringAttribute::kDescription, "Query generation 2");
  update.nodes[2].SetName("Results generation 1 complete");
  ui::AXTree tree(update);
  const auto facts = ProjectReports(*tree.root());
  ASSERT_TRUE(facts);
  EXPECT_EQ(facts->query_generation, 2u);
  EXPECT_EQ(facts->results_generation, 1u);
  EXPECT_FALSE(facts->results_complete);
}

TEST(ReportProjectionTest, RejectsUnrecognizedGenerationLabels) {
  auto update = Reports();
  update.nodes[1].AddStringAttribute(
      ax::mojom::StringAttribute::kDescription, "Query generation 01");
  ui::AXTree tree(update);
  EXPECT_FALSE(ProjectReports(*tree.root()));
}

TEST(ReportProjectionTest, FocusTransferBetweenTargetsInvalidatesBinding) {
  auto update = Reports();
  ui::AXTree row(update);
  update.tree_data.focus_id = 2;
  ui::AXTree field(update);
  const auto before = ProjectReports(*row.root());
  const auto after = ProjectReports(*field.root());
  ASSERT_TRUE(before && after);
  EXPECT_NE(*before, *after);
}

TEST(ReportProjectionTest, UnrelatedContentDoesNotChangeReportFacts) {
  auto before_update = Reports();
  ui::AXTree before_tree(before_update);
  const auto before = ProjectReports(*before_tree.root());
  ASSERT_TRUE(before);

  auto after_update = Reports();
  after_update.nodes[4].SetName("Notifications 1");
  ui::AXTree after_tree(after_update);
  const auto after = ProjectReports(*after_tree.root());
  ASSERT_TRUE(after);
  EXPECT_EQ(*after, *before);
}

}  // namespace
}  // namespace magican::live_automation
