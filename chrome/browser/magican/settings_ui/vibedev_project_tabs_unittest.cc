// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/vibedev_project_tabs.h"

#include <optional>
#include <string>
#include <vector>

#include "base/containers/span.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican {
namespace {

using Rank = VibeDevStudioWindowRank;

TEST(VibeDevProjectTabsTest, PanelStudioPrefersTheWindowHoldingTheProject) {
  // Most recently active first. The front window is a different workspace
  // window; the project's verified tab lives in a later one.
  const std::vector<Rank> windows = {
      {.in_scope = true, .project = 0, .on_screen = true},
      {.in_scope = true, .project = 1, .on_screen = true},
      {.in_scope = true, .project = 3, .on_screen = false},
      {.in_scope = true, .project = 2, .on_screen = true},
  };
  EXPECT_EQ(std::optional<size_t>(2), PickVibeDevStudioWindow(windows));
}

TEST(VibeDevProjectTabsTest, PanelStudioKeepsActivationOrderForEqualMatches) {
  const std::vector<Rank> windows = {
      {.in_scope = true, .project = 0, .on_screen = true},
      {.in_scope = true, .project = 2, .on_screen = false},
      {.in_scope = true, .project = 2, .on_screen = true},
  };
  EXPECT_EQ(std::optional<size_t>(1), PickVibeDevStudioWindow(windows));
}

TEST(VibeDevProjectTabsTest, PanelStudioFallsBackToTheFrontWindow) {
  const std::vector<Rank> windows = {
      {.in_scope = true, .project = 0, .on_screen = false},
      {.in_scope = true, .project = 0, .on_screen = true},
      {.in_scope = true, .project = 0, .on_screen = true},
  };
  EXPECT_EQ(std::optional<size_t>(1), PickVibeDevStudioWindow(windows));
}

TEST(VibeDevProjectTabsTest, PanelStudioRestoresAMinimizedWindow) {
  const std::vector<Rank> windows = {
      {.in_scope = true, .project = 0, .on_screen = false},
      {.in_scope = true, .project = 0, .on_screen = false},
  };
  EXPECT_EQ(std::optional<size_t>(0), PickVibeDevStudioWindow(windows));
  EXPECT_EQ(std::nullopt, PickVibeDevStudioWindow(base::span<const Rank>()));
}

TEST(VibeDevProjectTabsTest, PanelStudioNeverPicksAnotherWorkspace) {
  // Workspace B is in front and even holds a verified tab of the same
  // project ID. The panel is scoped to A, whose only window is behind.
  const std::vector<Rank> windows = {
      {.in_scope = false, .project = 3, .on_screen = true},
      {.in_scope = true, .project = 1, .on_screen = false},
  };
  EXPECT_EQ(std::optional<size_t>(1), PickVibeDevStudioWindow(windows));
}

TEST(VibeDevProjectTabsTest, PanelStudioOpensAnUnopenedProjectInItsScope) {
  // B is in front, A holds the project, and neither window has opened that
  // project's tab. A's on-screen window beats its minimized one; B is
  // never the fallback front window.
  const std::vector<Rank> windows = {
      {.in_scope = false, .project = 0, .on_screen = true},
      {.in_scope = true, .project = 0, .on_screen = false},
      {.in_scope = true, .project = 0, .on_screen = true},
  };
  EXPECT_EQ(std::optional<size_t>(2), PickVibeDevStudioWindow(windows));

  const std::vector<Rank> minimized = {
      {.in_scope = false, .project = 0, .on_screen = true},
      {.in_scope = true, .project = 0, .on_screen = false},
  };
  EXPECT_EQ(std::optional<size_t>(1), PickVibeDevStudioWindow(minimized));
}

TEST(VibeDevProjectTabsTest, PanelStudioFailsWithNoWindowInScope) {
  // Only other workspaces are open. The panel fails honestly instead of
  // opening the project through the front window of another workspace.
  const std::vector<Rank> windows = {
      {.in_scope = false, .project = 0, .on_screen = true},
      {.in_scope = false, .project = 3, .on_screen = false},
  };
  EXPECT_EQ(std::nullopt, PickVibeDevStudioWindow(windows));
}

TEST(VibeDevProjectTabsTest, SelectorsAreBoundedIdentifiers) {
  EXPECT_TRUE(IsVibeDevSelector("fare-tracker_2"));
  EXPECT_FALSE(IsVibeDevSelector(""));
  EXPECT_FALSE(IsVibeDevSelector("../x"));
  EXPECT_FALSE(IsVibeDevSelector(std::string(129, 'a')));
}

}  // namespace
}  // namespace magican
