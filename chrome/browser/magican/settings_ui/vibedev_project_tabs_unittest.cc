// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/vibedev_project_tabs.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "chrome/browser/magican/startup/vibedev_tab_history.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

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

TEST(VibeDevProjectTabsTest, TerminalDestinationSelectsRunAndFreshLanding) {
  const GURL first = startup::VibeDevTerminalDestination(
      "site", "run-2", "vibedev", "session-2");
  const GURL second = startup::VibeDevTerminalDestination(
      "site", "run-2", "vibedev", "session-2");
  constexpr std::string_view kLanding =
      "project=site&task=run-2&terminal=vibedev&terminal_session=session-2&n=";
  EXPECT_TRUE(first.query().starts_with(kLanding));
  EXPECT_GT(first.query().size(), kLanding.size());
  EXPECT_TRUE(second.query().starts_with(kLanding));
  EXPECT_NE(first, second);
}

TEST(VibeDevProjectTabsTest, OtherLandingsClearPreviousTerminalRequest) {
  const GURL terminal = startup::VibeDevTerminalDestination(
      "site", "run-2", "vibedev", "session-2");
  const GURL ordinary = startup::VibeDevStudioDestination(
      terminal, "run-3", /*show_preview=*/false);
  EXPECT_EQ("project=site&task=run-3", ordinary.query());
  const GURL preview = startup::VibeDevStudioDestination(
      terminal, "run-3", /*show_preview=*/true);
  EXPECT_TRUE(preview.query().starts_with("project=site&task=run-3&n="));
  EXPECT_TRUE(preview.query().ends_with("&stage=preview"));
  const GURL diff = startup::VibeDevStudioDestination(
      terminal, "run-3", /*show_preview=*/false, "change-2");
  EXPECT_TRUE(diff.query().starts_with("project=site&task=run-3&n="));
  EXPECT_TRUE(diff.query().ends_with("&diff=change-2"));
}

TEST(VibeDevProjectTabsTest, OtherLandingsClearAllTerminalSelectors) {
  const GURL old(
      "chrome-untrusted://magican-app/"
      "vibe?project=site&task=run-2&terminal=vibedev"
      "&terminal_session=session-2&%74erminal_session=session-3&n=old");
  EXPECT_EQ("project=site&task=run-3",
            startup::VibeDevStudioDestination(old, "run-3", false).query());
}

TEST(VibeDevProjectTabsTest, SelectorsAreBoundedIdentifiers) {
  EXPECT_TRUE(IsVibeDevSelector("fare-tracker_2"));
  EXPECT_FALSE(IsVibeDevSelector(""));
  EXPECT_FALSE(IsVibeDevSelector("../x"));
  EXPECT_FALSE(IsVibeDevSelector(std::string(129, 'a')));
}

TEST(VibeDevProjectTabsTest, PreviewRequiresMatchingListenerProof) {
  const auto response = [](const std::string& local_url,
                           const std::string& origin,
                           const std::string& generation) {
    return R"({"ready":true,"port":5173,"local_url":")" + local_url +
           R"(","verified_listener":{"origin":")" + origin +
           R"(","generation":")" + generation + R"("}})";
  };
  constexpr char kGeneration[] = "0f8fad5b-d9cb-469f-a165-70867728950e";
  using internal::ParseVerifiedVibeDevPreviewUrl;
  EXPECT_EQ(GURL("http://localhost:5173/"),
            ParseVerifiedVibeDevPreviewUrl(
                response("http://localhost:5173/", "http://localhost:5173",
                         kGeneration),
                3002));
  EXPECT_FALSE(ParseVerifiedVibeDevPreviewUrl(
                   response("http://localhost:5173/", "http://localhost:5174",
                            kGeneration),
                   3002)
                   .is_valid());
  EXPECT_FALSE(ParseVerifiedVibeDevPreviewUrl(
                   response("http://localhost:5173/", "http://localhost:5173",
                            "retired"),
                   3002)
                   .is_valid());
  EXPECT_FALSE(ParseVerifiedVibeDevPreviewUrl(
                   response("http://127.0.0.1:5173/", "http://127.0.0.1:5173",
                            kGeneration),
                   3002)
                   .is_valid());
  EXPECT_FALSE(ParseVerifiedVibeDevPreviewUrl(
                   response("http://localhost:5173/", "http://localhost:5173",
                            kGeneration),
                   5173)
                   .is_valid());
  EXPECT_FALSE(ParseVerifiedVibeDevPreviewUrl(
                   R"({"ready":true,"port":5173,"local_url":"http://localhost:5173/"})",
                   3002)
                   .is_valid());
}

}  // namespace
}  // namespace magican
