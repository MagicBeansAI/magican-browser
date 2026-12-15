// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/side_panel/magican/magican_side_panel_coordinator.h"

#include "chrome/browser/ui/views/side_panel/magican/magican_panel_document_path.h"
#include "chrome/browser/ui/views/side_panel/magican/retired_host_column.h"

#include <optional>
#include <string>
#include <string_view>

#include "base/test/scoped_command_line.h"
#include "build/build_config.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_chrome_untrusted_scheme_for_test.h"
#include "chrome/common/magican_ui_origin.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/view.h"
#include "url/gurl.h"

namespace {

GURL DefaultUiOrigin() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  return GURL(chrome::kPackagedMagicanUiOrigin);
#else
  return GURL(chrome::kMagicianEngineOrigin);
#endif
}

}  // namespace

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "base/test/scoped_feature_list.h"
#include "chrome/common/magican_features.h"
#endif
#if BUILDFLAG(IS_MAC)
#include "chrome/browser/ui/views/side_panel/magican/magican_thread_action_state.h"
#endif

TEST(MagicanSidePanelCoordinatorTest, ResolveUiOriginAcceptsLoopbackHttpOnly) {
  const GURL fallback = DefaultUiOrigin();
  EXPECT_EQ(MagicanSidePanelCoordinator::ResolveUiOrigin(""), fallback);
#if defined(OFFICIAL_BUILD)
  EXPECT_EQ(
      MagicanSidePanelCoordinator::ResolveUiOrigin("http://localhost:5173"),
      fallback);
  EXPECT_EQ(
      MagicanSidePanelCoordinator::ResolveUiOrigin("https://127.0.0.1:3002"),
      fallback);
#else
  EXPECT_EQ(
      MagicanSidePanelCoordinator::ResolveUiOrigin("http://localhost:5173"),
      GURL("http://localhost:5173"));
  EXPECT_EQ(
      MagicanSidePanelCoordinator::ResolveUiOrigin("https://127.0.0.1:3002"),
      GURL("https://127.0.0.1:3002"));
#endif
  EXPECT_EQ(
      MagicanSidePanelCoordinator::ResolveUiOrigin("https://evil.example"),
      fallback);
  EXPECT_EQ(
      MagicanSidePanelCoordinator::ResolveUiOrigin("http://user@127.0.0.1:3002"),
      fallback);
  EXPECT_EQ(
      MagicanSidePanelCoordinator::ResolveUiOrigin("http://127.0.0.1:3002/path"),
      fallback);

  // Loopback is kept only when preview is allowed. Official builds pass false.
  EXPECT_EQ(fallback,
            chrome::ResolveMagicanUiOrigin("http://127.0.0.1:3002", false));
  EXPECT_EQ(GURL("http://127.0.0.1:3002"),
            chrome::ResolveMagicanUiOrigin("http://127.0.0.1:3002", true));
  EXPECT_EQ(fallback, chrome::ResolveMagicanUiOrigin(
                          "http://localhost:5173/path", true));
}

TEST(MagicanSidePanelCoordinatorTest, PanelOriginFollowsTheDocumentedDevSwitch) {
  const GURL fallback = DefaultUiOrigin();
  const GURL vite("http://127.0.0.1:5173");
  const GURL alias("http://127.0.0.1:3002");

  {
    base::test::ScopedCommandLine command_line;
    command_line.GetProcessCommandLine()->AppendSwitchASCII(
        switches::kMagicanUiDevUrl, "http://127.0.0.1:5173");
#if defined(OFFICIAL_BUILD)
    EXPECT_EQ(MagicanSidePanelCoordinator::GetUiOrigin(), fallback);
#else
    EXPECT_EQ(MagicanSidePanelCoordinator::GetUiOrigin(), vite);
#endif
  }

  {
    base::test::ScopedCommandLine command_line;
    base::CommandLine* process = command_line.GetProcessCommandLine();
    process->AppendSwitchASCII(switches::kMagicanUiDevUrl,
                               "http://127.0.0.1:5173");
    process->AppendSwitchASCII(switches::kMagicanUiOrigin,
                               "http://127.0.0.1:3002");
#if defined(OFFICIAL_BUILD)
    EXPECT_EQ(MagicanSidePanelCoordinator::GetUiOrigin(), fallback);
#else
    EXPECT_EQ(MagicanSidePanelCoordinator::GetUiOrigin(), vite);
    EXPECT_NE(MagicanSidePanelCoordinator::GetUiOrigin(), alias);
#endif
  }

  {
    base::test::ScopedCommandLine command_line;
    command_line.GetProcessCommandLine()->AppendSwitchASCII(
        switches::kMagicanUiOrigin, "http://127.0.0.1:3002");
#if defined(OFFICIAL_BUILD)
    EXPECT_EQ(MagicanSidePanelCoordinator::GetUiOrigin(), fallback);
#else
    EXPECT_EQ(MagicanSidePanelCoordinator::GetUiOrigin(), alias);
#endif
  }

  {
    base::test::ScopedCommandLine command_line;
    command_line.GetProcessCommandLine()->AppendSwitchASCII(
        switches::kMagicanUiDevUrl, "https://evil.example");
    EXPECT_EQ(MagicanSidePanelCoordinator::GetUiOrigin(), fallback);
  }
}

TEST(MagicanSidePanelCoordinatorTest, ConfinesNavigationsToPackagedUiOrigin) {
  [[maybe_unused]] magican::ScopedChromeUntrustedAuthorityForTest
      chrome_untrusted_authority;
  const GURL ui_origin(chrome::kPackagedMagicanUiOrigin);

  EXPECT_TRUE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("chrome-untrusted://magican-app/side-panel#tab=42")));
  EXPECT_TRUE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin,
      GURL("chrome-untrusted://magican-app/login?redirectTo=/side-panel")));
  EXPECT_TRUE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      ui_origin, GURL("chrome-untrusted://magican-app/side-panel"),
      /*allow_offline_ui=*/false));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("http://127.0.0.1:3002/side-panel")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("chrome-untrusted://evil.example/side-panel")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("chrome-untrusted://magican-app:9/side-panel")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("chrome-untrusted://user@magican-app/side-panel")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("chrome://magican-app/side-panel")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("javascript:alert(1)")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("chrome://magican-offline/?target=%2Fthread")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      GURL("http://127.0.0.1:3002"),
      GURL("chrome-untrusted://magican-app/side-panel")));
}

TEST(MagicanSidePanelCoordinatorTest, ConfinesNavigationsToUiOrigin) {
  const GURL ui_origin("http://127.0.0.1:3002");

  EXPECT_TRUE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("http://127.0.0.1:3002/side-panel#tab=42")));
  EXPECT_TRUE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("http://127.0.0.1:3002/login?redirectTo=/side-panel")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("https://example.com/")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("http://localhost:3002/side-panel")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("http://user@127.0.0.1:3002/side-panel")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("chrome://settings")));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedNavigationUrl(
      ui_origin, GURL("javascript:alert(1)")));
}

TEST(MagicanSidePanelCoordinatorTest, FormatsStrictTabFragmentByEligibility) {
  const GURL ui_origin("http://127.0.0.1:3002");

  EXPECT_EQ(
      MagicanSidePanelCoordinator::FormatTabFragment(
          ui_origin, GURL("https://news.ycombinator.com/"),
          GURL("https://news.ycombinator.com/"),
          /*is_off_the_record=*/false, 42),
      "tab=42");

  // Incognito, invalid id, non-HTTP(S), and Magician UI origins yield empty "tab=".
  EXPECT_EQ(
      MagicanSidePanelCoordinator::FormatTabFragment(
          ui_origin, GURL("https://news.ycombinator.com/"),
          GURL("https://news.ycombinator.com/"),
          /*is_off_the_record=*/true, 42),
      "tab=");
  EXPECT_EQ(
      MagicanSidePanelCoordinator::FormatTabFragment(
          ui_origin, GURL("https://news.ycombinator.com/"),
          GURL("https://news.ycombinator.com/"),
          /*is_off_the_record=*/false, 0),
      "tab=");
  EXPECT_EQ(
      MagicanSidePanelCoordinator::FormatTabFragment(
          ui_origin, GURL("chrome://settings"), GURL("chrome://settings"),
          /*is_off_the_record=*/false, 42),
      "tab=");
  EXPECT_EQ(
      MagicanSidePanelCoordinator::FormatTabFragment(
          ui_origin, GURL("http://127.0.0.1:3002/chat"),
          GURL("http://127.0.0.1:3002/chat"),
          /*is_off_the_record=*/false, 42),
      "tab=");
  EXPECT_EQ(
      MagicanSidePanelCoordinator::FormatTabFragment(
          GURL("http://localhost:5173"), GURL("http://localhost:5173/work"),
          GURL("http://localhost:5173/work"),
          /*is_off_the_record=*/false, 42),
      "tab=");
  EXPECT_EQ(
      MagicanSidePanelCoordinator::FormatTabFragment(
          ui_origin, GURL("https://example.com/"),
          GURL("http://127.0.0.1:3002/login"),
          /*is_off_the_record=*/false, 42),
      "tab=");
}

// C2 swap r2 (I1, I2): the push compares with what the panel committed,
// or with the coordinator's push still in flight.
TEST(MagicanSidePanelCoordinatorTest, PushesTheFragmentTheCommittedPageLacks) {
  const GURL ui_origin("http://127.0.0.1:3002");
  const GURL panel("http://127.0.0.1:3002/side-panel");

  // After a login round trip the panel page committed without its hash.
  EXPECT_EQ(GURL("http://127.0.0.1:3002/side-panel#tab=42"),
            MagicanSidePanelCoordinator::FragmentPushTarget(
                ui_origin, panel, std::nullopt, "tab=42"));
  // A stale push committed after the user switched back: the committed ref
  // is corrected.
  EXPECT_EQ(GURL("http://127.0.0.1:3002/side-panel#tab=7"),
            MagicanSidePanelCoordinator::FragmentPushTarget(
                ui_origin, GURL("http://127.0.0.1:3002/side-panel#tab=9"),
                std::nullopt, "tab=7"));
  EXPECT_EQ(GURL("http://127.0.0.1:3002/side-panel/#tab="),
            MagicanSidePanelCoordinator::FragmentPushTarget(
                ui_origin, GURL("http://127.0.0.1:3002/side-panel/#tab=9"),
                std::nullopt, "tab="));
  // Already right: nothing to push.
  EXPECT_FALSE(MagicanSidePanelCoordinator::FragmentPushTarget(
      ui_origin, GURL("http://127.0.0.1:3002/side-panel#tab=42"), std::nullopt,
      "tab=42"));
  // Not the panel page, or not on the UI origin: never pushed.
  EXPECT_FALSE(MagicanSidePanelCoordinator::FragmentPushTarget(
      ui_origin, GURL("http://127.0.0.1:3002/login"), std::nullopt, "tab=42"));
  EXPECT_FALSE(MagicanSidePanelCoordinator::FragmentPushTarget(
      ui_origin, GURL("https://example.com/side-panel"), std::nullopt,
      "tab=42"));
}

// swap-X3-p1panel-fixes I2: an identical push still in flight is not
// restarted, and a newer fragment overtakes it at once.
TEST(MagicanSidePanelCoordinatorTest, CoalescesWithThePushInFlight) {
  const GURL ui_origin("http://127.0.0.1:3002");
  const GURL panel("http://127.0.0.1:3002/side-panel#tab=9");

  // Same as the push in flight: nothing, even though the committed ref is
  // still the old one (an error page recovering, a title update).
  EXPECT_FALSE(MagicanSidePanelCoordinator::FragmentPushTarget(
      ui_origin, panel, "tab=42", "tab=42"));
  // A newer active tab: pushed now, not after the stale push lands.
  EXPECT_EQ(GURL("http://127.0.0.1:3002/side-panel#tab=7"),
            MagicanSidePanelCoordinator::FragmentPushTarget(ui_origin, panel,
                                                            "tab=42", "tab=7"));
  // Switching back to the committed tab while another push is in flight
  // (A -> B -> A): pushed, so the in-flight B is overtaken.
  EXPECT_EQ(GURL("http://127.0.0.1:3002/side-panel#tab=9"),
            MagicanSidePanelCoordinator::FragmentPushTarget(ui_origin, panel,
                                                            "tab=42", "tab=9"));
}

// Contract v1 §4.6, amendment 7: the page asks for a bind ticket with #bind
// on the panel page, and the fragment then carries it.
TEST(MagicanSidePanelCoordinatorTest, RecognisesTheBindTicketRequest) {
  const GURL ui_origin("http://127.0.0.1:3002");
  const std::optional<MagicanSidePanelCoordinator::BindTicketRequest> request =
      MagicanSidePanelCoordinator::ParseBindTicketRequest(
          ui_origin,
          GURL(
              "http://127.0.0.1:3002/side-panel#bind=42&gen=7&nonce=a1b2c3d4"));
  ASSERT_TRUE(request);
  EXPECT_EQ(42, request->tab_id);
  EXPECT_EQ(7u, request->generation);
  EXPECT_EQ("a1b2c3d4", request->nonce);
  EXPECT_TRUE(MagicanSidePanelCoordinator::ParseBindTicketRequest(
      ui_origin,
      GURL("http://127.0.0.1:3002/side-panel/#bind=7&gen=0&nonce=A_b-1234Z")));
  for (const char* url : {
           "http://127.0.0.1:3002/side-panel#bind",
           "http://127.0.0.1:3002/side-panel#bind=42",
           "http://127.0.0.1:3002/side-panel#bind=42&gen=",
           "http://127.0.0.1:3002/side-panel#bind=42&gen=07",
           "http://127.0.0.1:3002/side-panel#bind=42&gen=-1",
           "http://127.0.0.1:3002/side-panel#bind=0&gen=3",
           "http://127.0.0.1:3002/side-panel#bind=042&gen=3",
           "http://127.0.0.1:3002/side-panel#bind=4x&gen=3",
           "http://127.0.0.1:3002/side-panel#bind=99999999999&gen=3",
           "http://127.0.0.1:3002/side-panel#bind=4&gen=3",
           "http://127.0.0.1:3002/side-panel#bind=4&gen=3&nonce=short",
           "http://127.0.0.1:3002/side-panel#bind=4&gen=3&nonce=has.dot1",
           "http://127.0.0.1:3002/side-panel#bind=4&gen=3&nonce=abcdefgh&x=1",
           "http://127.0.0.1:3002/side-panel#bind=4&nonce=abcdefgh&gen=3",
           "http://127.0.0.1:3002/side-panel#bind=4&gen=3&x=1",
           "http://127.0.0.1:3002/side-panel#tab=4&gen=3",
           "http://127.0.0.1:3002/login#bind=4&gen=3",
           "https://example.com/side-panel#bind=4&gen=3",
       }) {
    EXPECT_FALSE(MagicanSidePanelCoordinator::ParseBindTicketRequest(ui_origin,
                                                                     GURL(url)))
        << url;
  }
}

// swap-X3-C2-bindticket-r1 re-check, Critical: the fragment carries the
// document generation the page must echo.
TEST(MagicanSidePanelCoordinatorTest, AppendsTheDocumentGenerationToATab) {
  EXPECT_EQ("tab=42&gen=7",
            MagicanSidePanelCoordinator::WithDocumentGeneration("tab=42", 7));
  EXPECT_EQ("tab=",
            MagicanSidePanelCoordinator::WithDocumentGeneration("tab=", 7));
}

// swap-X3-C2-bindticket-r1, Critical 2: the ticket reaches the page in a
// postMessage, never in a URL.
TEST(MagicanSidePanelCoordinatorTest, FormatsTheBindTicketMessage) {
  EXPECT_EQ(R"({"nonce":"a1b2c3d4","tabId":42,)"
            R"("ticket":"0123456789abcdef0123456789abcdef",)"
            R"("type":"magican.bindTicket"})",
            MagicanSidePanelCoordinator::BindTicketMessage(
                42, "0123456789abcdef0123456789abcdef", "a1b2c3d4"));
  // A denial echoes the nonce too.
  EXPECT_EQ(R"({"nonce":"a1b2c3d4","tabId":0,"ticket":null,)"
            R"("type":"magican.bindTicket"})",
            MagicanSidePanelCoordinator::BindTicketMessage(42, "", "a1b2c3d4"));
  EXPECT_EQ(R"({"tabId":0,"ticket":null,"type":"magican.bindTicket"})",
            MagicanSidePanelCoordinator::BindTicketMessage(42, "", ""));
}

TEST(MagicanPanelDocumentPathTest, AlwaysLoadsTheToolDocument) {
  EXPECT_EQ(std::string_view("/side-panel"),
            magican::MagicanPanelDocumentPath());
}

TEST(MagicanSidePanelCoordinatorTest, RetiredHostDropsOnlyTheMagicanColumn) {
  EXPECT_TRUE(MagicanSidePanelCoordinator::RetiredHostDropsColumn(true, true));
  EXPECT_FALSE(
      MagicanSidePanelCoordinator::RetiredHostDropsColumn(true, false));
  EXPECT_FALSE(
      MagicanSidePanelCoordinator::RetiredHostDropsColumn(false, true));
  EXPECT_FALSE(
      MagicanSidePanelCoordinator::RetiredHostDropsColumn(false, false));
}

TEST(MagicanSidePanelCoordinatorTest, RetiredHostClearsPreviousToolBounds) {
  constexpr gfx::Rect kBookmarks(800, 80, 360, 640);
  constexpr gfx::Size kPanelMinimum(360, 200);
  views::View panel;
  views::View animation_content;

  panel.SetBoundsRect(RetiredHostPanelBounds(false, kBookmarks));
  animation_content.SetBoundsRect(RetiredHostPanelBounds(false, kBookmarks));
  EXPECT_EQ(kBookmarks, panel.bounds());
  EXPECT_EQ(kBookmarks, animation_content.bounds());
  EXPECT_EQ(kPanelMinimum, RetiredHostPanelMinimum(false, kPanelMinimum));

  panel.SetBoundsRect(RetiredHostPanelBounds(true, panel.bounds()));
  animation_content.SetBoundsRect(
      RetiredHostPanelBounds(true, animation_content.bounds()));
  EXPECT_TRUE(panel.bounds().IsEmpty());
  EXPECT_TRUE(animation_content.bounds().IsEmpty());
  EXPECT_TRUE(RetiredHostPanelMinimum(true, kPanelMinimum).IsEmpty());

  panel.SetBoundsRect(RetiredHostPanelBounds(false, kBookmarks));
  animation_content.SetBoundsRect(RetiredHostPanelBounds(false, kBookmarks));
  EXPECT_EQ(kBookmarks, panel.bounds());
  EXPECT_EQ(kBookmarks, animation_content.bounds());
  EXPECT_EQ(kPanelMinimum, RetiredHostPanelMinimum(false, kPanelMinimum));
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
TEST(MagicanSidePanelCoordinatorTest, PackagedFloorRetiresThreadPanelRoute) {
  [[maybe_unused]] magican::ScopedChromeUntrustedAuthorityForTest authority;
  base::test::ScopedFeatureList floor;
  floor.InitAndEnableFeature(chrome::features::kMagicanComposerBar);
  const GURL origin(chrome::kPackagedMagicanUiOrigin);
  const GURL thread = origin.Resolve("/thread?session=old");
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      origin, thread, /*allow_offline_ui=*/true));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      origin, origin.Resolve("/thread/"), /*allow_offline_ui=*/true));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      origin, origin.Resolve("/side-panel/thread?session=old"),
      /*allow_offline_ui=*/true));
  EXPECT_TRUE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      origin, origin.Resolve("/side-panel"), /*allow_offline_ui=*/true));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      origin, thread, /*allow_offline_ui=*/false));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      origin, GURL("chrome-untrusted://other/thread"),
      /*allow_offline_ui=*/false));
}

TEST(MagicanSidePanelCoordinatorTest, PackagedFloorRejectsChatInToolPanel) {
  [[maybe_unused]] magican::ScopedChromeUntrustedAuthorityForTest authority;
  base::test::ScopedFeatureList floor(chrome::features::kMagicanComposerBar);
  const GURL origin(chrome::kPackagedMagicanUiOrigin);
  for (const auto* path :
       {"/chat?session=one", "/chat/", "/%63hat", "/t/example/chat",
        "/t/example/chat/", "/%74/example/ch%61t", "/%74hread",
        "/side-panel/thre%61d"}) {
    EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
        origin, origin.Resolve(path), /*allow_offline_ui=*/true));
  }
  for (const auto* path : {"/side-panel", "/chat/files", "/t/example/tasks",
                           "/t/example%2Fchat"}) {
    EXPECT_TRUE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
        origin, origin.Resolve(path), /*allow_offline_ui=*/true));
  }
  // AU2.composer.77: the development origin is a floor host while the
  // Composer bar is enabled, so its panel refuses chat routes too.
  const GURL development("http://localhost:5173");
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      development, development.Resolve("/t/example/chat"),
      /*allow_offline_ui=*/true));
  EXPECT_TRUE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      development, development.Resolve("/t/example/tasks"),
      /*allow_offline_ui=*/true));
}

TEST(MagicanSidePanelCoordinatorTest, EveryHostRetiresPanelSearchRoute) {
  [[maybe_unused]] magican::ScopedChromeUntrustedAuthorityForTest authority;
  base::test::ScopedFeatureList floor;
  floor.InitAndDisableFeature(chrome::features::kMagicanComposerBar);
  for (const GURL& origin : {GURL(chrome::kPackagedMagicanUiOrigin),
                            GURL("http://localhost:5173")}) {
    for (const auto* path :
         {"/search", "/search/", "/search?query=notes", "/s%65arch"}) {
      EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
          origin, origin.Resolve(path), /*allow_offline_ui=*/true))
          << origin << ' ' << path;
    }
    EXPECT_TRUE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
        origin, origin.Resolve("/side-panel"), /*allow_offline_ui=*/true));
  }
}

TEST(MagicanSidePanelCoordinatorTest, RetiredThreadDocumentHasNoPanelTicket) {
  const GURL origin("http://localhost:5173");
  const GURL thread("http://localhost:5173/side-panel/thread?session=existing");
  const GURL request(
      "http://localhost:5173/side-panel/thread?session=existing"
      "#bind=42&gen=9&nonce=thread_9");
  base::test::ScopedFeatureList phase3;
  phase3.InitAndEnableFeature(chrome::features::kMagicanPhase3);
  // AU2.composer.77 and AU1.shell.R5: the development origin is a floor host
  // while the Composer bar is enabled, and the native Thread document host is
  // retired on every host.
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      origin, thread, /*allow_offline_ui=*/true));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      origin, origin.Resolve("/%73ide-panel/thread"),
      /*allow_offline_ui=*/true));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      origin, origin.Resolve("/thread?session=existing"),
      /*allow_offline_ui=*/true));
  EXPECT_FALSE(MagicanSidePanelCoordinator::FragmentPushTarget(
      origin, thread, std::nullopt, "tab=42&gen=9"));
  EXPECT_FALSE(
      MagicanSidePanelCoordinator::ParseBindTicketRequest(origin, request));
}

TEST(MagicanSidePanelCoordinatorTest, DevThreadRouteStaysRetiredWithTheBarOff) {
  // Even with the Composer bar switched off, the native Thread document host
  // is retired (AU1.shell.R5); only the tool document keeps bind tickets.
  base::test::ScopedFeatureList bar_off;
  bar_off.InitAndDisableFeature(chrome::features::kMagicanComposerBar);
  const GURL origin("http://localhost:5173");
  const GURL thread = origin.Resolve("/side-panel/thread?session=existing");
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      origin, thread, /*allow_offline_ui=*/true));
  EXPECT_FALSE(MagicanSidePanelCoordinator::FragmentPushTarget(
      origin, thread, std::nullopt, "tab=42&gen=9"));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      origin, origin.Resolve("/thread?session=existing"),
      /*allow_offline_ui=*/true));
}

TEST(MagicanSidePanelCoordinatorTest, NonFloorPanelRefusesChatRoutes) {
  // AU2.composer.77: the side panel is a tools surface on every host. With
  // the Composer bar switched off the floor cannot own chat, and chat
  // custody is the full Chat page in a normal tab — so the panel refuses
  // chat routes exactly as it does on a floor host, while tools routes
  // stay admitted.
  [[maybe_unused]] magican::ScopedChromeUntrustedAuthorityForTest authority;
  base::test::ScopedFeatureList bar_off;
  bar_off.InitAndDisableFeature(chrome::features::kMagicanComposerBar);
  const GURL packaged(chrome::kPackagedMagicanUiOrigin);
  for (const auto* path :
       {"/chat?session=one", "/chat/", "/%63hat", "/t/example/chat",
        "/t/example/chat/", "/%74/example/ch%61t", "/%74hread"}) {
    EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
        packaged, packaged.Resolve(path), /*allow_offline_ui=*/true))
        << path;
  }
  for (const auto* path : {"/side-panel", "/t/example/tasks"}) {
    EXPECT_TRUE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
        packaged, packaged.Resolve(path), /*allow_offline_ui=*/true))
        << path;
  }
  // With the bar off the development origin is a non-floor host too, and it
  // loses the in-panel chat admission with the packaged one.
  const GURL development("http://localhost:5173");
  for (const auto* path : {"/chat", "/t/example/chat"}) {
    EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
        development, development.Resolve(path), /*allow_offline_ui=*/true))
        << path;
  }
  EXPECT_TRUE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      development, development.Resolve("/t/example/tasks"),
      /*allow_offline_ui=*/true));

  // R1: the refused packaged bar-off navigation still reaches its old
  // outcome — the full Chat page in a normal tab. The chat family hands off
  // verbatim (query and fragment preserved); retired thread addresses
  // forward to /chat with the query preserved, the app's own rewrite.
  const GURL chat = packaged.Resolve("/chat?session=one");
  EXPECT_EQ(chat, MagicanSidePanelCoordinator::PackagedChatTabDestination(
                      packaged, chat));
  const GURL thread_chat = packaged.Resolve("/t/example/chat?session=one");
  EXPECT_EQ(thread_chat,
            MagicanSidePanelCoordinator::PackagedChatTabDestination(
                packaged, thread_chat));
  EXPECT_EQ(packaged.Resolve("/chat?session=old#note"),
            MagicanSidePanelCoordinator::PackagedChatTabDestination(
                packaged, packaged.Resolve("/thread?session=old#note")));
  EXPECT_EQ(packaged.Resolve("/chat?session=old"),
            MagicanSidePanelCoordinator::PackagedChatTabDestination(
                packaged, packaged.Resolve("/side-panel/thread?session=old")));
  // No destination where the floor owns chat, for non-chat packaged routes,
  // or for anything the packaged verification does not admit.
  {
    base::test::ScopedFeatureList floor(chrome::features::kMagicanComposerBar);
    EXPECT_FALSE(MagicanSidePanelCoordinator::PackagedChatTabDestination(
                     packaged, chat)
                     .is_valid());
  }
  EXPECT_FALSE(MagicanSidePanelCoordinator::PackagedChatTabDestination(
                   packaged, packaged.Resolve("/side-panel"))
                   .is_valid());
  EXPECT_FALSE(MagicanSidePanelCoordinator::PackagedChatTabDestination(
                   packaged, GURL("chrome-untrusted://other/chat"))
                   .is_valid());
  EXPECT_FALSE(MagicanSidePanelCoordinator::PackagedChatTabDestination(
                   development, development.Resolve("/chat?session=one"))
                   .is_valid());
}

TEST(MagicanSidePanelCoordinatorTest, LoomCannotMountInTheRightPanel) {
  [[maybe_unused]] magican::ScopedChromeUntrustedAuthorityForTest authority;
  base::test::ScopedFeatureList floor;
  floor.InitAndDisableFeature(chrome::features::kMagicanComposerBar);
  for (const GURL& origin : {GURL(chrome::kPackagedMagicanUiOrigin),
                            GURL("http://localhost:5173")}) {
    for (const auto* path : {"/loom", "/loom/", "/l%6fom", "/loom?left-loom=1"}) {
      EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
          origin, origin.Resolve(path), /*allow_offline_ui=*/true))
          << origin << ' ' << path;
    }
    EXPECT_TRUE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
        origin, origin.Resolve("/side-panel"), /*allow_offline_ui=*/true));
  }
}

TEST(MagicanSidePanelCoordinatorTest, PackagedFloorClassifiesRetiredSurfaces) {
  [[maybe_unused]] magican::ScopedChromeUntrustedAuthorityForTest authority;
  base::test::ScopedFeatureList floor(chrome::features::kMagicanComposerBar);
  using Surface = MagicanSidePanelCoordinator::RetiredPanelSurface;
  const GURL origin(chrome::kPackagedMagicanUiOrigin);

  EXPECT_EQ(Surface::kLoom,
            MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
                origin, origin.Resolve("/loom")));
  EXPECT_EQ(Surface::kLoom,
            MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
                origin, origin.Resolve("/side-panel#focus-left-loom")));
  EXPECT_EQ(Surface::kLoom,
            MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
                origin, origin.Resolve("/loom/")));
  EXPECT_EQ(Surface::kEar,
            MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
                origin, origin.Resolve("/everyday-magic/ear")));
  EXPECT_EQ(Surface::kEar,
            MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
                origin, origin.Resolve("/everyday-magic/ear#loudness=quiet")));
  EXPECT_EQ(Surface::kRuns,
            MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
                origin, origin.Resolve("/side-panel")));
  EXPECT_EQ(Surface::kRuns,
            MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
                origin, origin.Resolve("/side-panel/#tab=42&gen=3")));

  for (const auto* path :
       {"/everyday-magic/ear?x=1", "/everyday-magic/earnest",
        "/everyday-magic", "/side-panel/thread", "/chat", "/live-work",
        "/settings"}) {
    EXPECT_EQ(Surface::kFullPage,
              MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
                  origin, origin.Resolve(path)))
        << path;
  }
  EXPECT_EQ(Surface::kNone,
            MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
                origin, GURL("chrome-untrusted://other/side-panel")));

  const GURL development("http://localhost:5173");
  EXPECT_EQ(Surface::kEar,
            MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
                development, development.Resolve("/everyday-magic/ear")));
  EXPECT_EQ(Surface::kRuns,
            MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
                development, development.Resolve("/side-panel")));
  EXPECT_EQ(Surface::kLoom,
            MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
                development, development.Resolve("/loom")));
  EXPECT_EQ(Surface::kFullPage,
            MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
                development, development.Resolve("/settings")));
  EXPECT_EQ(Surface::kNone,
            MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
                development, GURL("http://localhost:5174/settings")));

  base::test::ScopedFeatureList disabled;
  disabled.InitAndDisableFeature(chrome::features::kMagicanComposerBar);
  EXPECT_EQ(Surface::kNone,
            MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
                origin, origin.Resolve("/side-panel")));
}

TEST(MagicanSidePanelCoordinatorTest, RetiredFloorSurfacesSteerUnlessAskPending) {
  using Surface = MagicanSidePanelCoordinator::RetiredPanelSurface;
  EXPECT_TRUE(
      MagicanSidePanelCoordinator::ShouldSteerRetiredPanelSurface(
          Surface::kRuns, /*has_pending_action=*/false));
  EXPECT_TRUE(
      MagicanSidePanelCoordinator::ShouldSteerRetiredPanelSurface(
          Surface::kEar, /*has_pending_action=*/false));
  EXPECT_FALSE(MagicanSidePanelCoordinator::ShouldSteerRetiredPanelSurface(
      Surface::kRuns, /*has_pending_action=*/true));
  EXPECT_FALSE(MagicanSidePanelCoordinator::ShouldSteerRetiredPanelSurface(
      Surface::kEar, /*has_pending_action=*/true));
  EXPECT_TRUE(
      MagicanSidePanelCoordinator::ShouldSteerRetiredPanelSurface(
          Surface::kFullPage, /*has_pending_action=*/false));
  EXPECT_FALSE(MagicanSidePanelCoordinator::ShouldSteerRetiredPanelSurface(
      Surface::kFullPage, /*has_pending_action=*/true));
  EXPECT_FALSE(MagicanSidePanelCoordinator::ShouldSteerRetiredPanelSurface(
      Surface::kLoom, /*has_pending_action=*/false));
  EXPECT_FALSE(MagicanSidePanelCoordinator::ShouldSteerRetiredPanelSurface(
      Surface::kNone, /*has_pending_action=*/false));
}

TEST(MagicanSidePanelCoordinatorTest, FloorHostDoesNotRegisterRightPanelEntry) {
  EXPECT_FALSE(MagicanSidePanelCoordinator::ShouldRegisterPanelEntry(true));
  EXPECT_TRUE(MagicanSidePanelCoordinator::ShouldRegisterPanelEntry(false));
}

TEST(MagicanSidePanelCoordinatorTest, RetiredPanelSteerDropsStaleGestureCommit) {
  EXPECT_TRUE(
      MagicanSidePanelCoordinator::IsCurrentPanelCommit(true, true, true));
  // A user-gesture commit followed by a passive document, entry or URL change
  // before the posted task runs must not spend the earlier gesture.
  EXPECT_FALSE(
      MagicanSidePanelCoordinator::IsCurrentPanelCommit(false, true, true));
  EXPECT_FALSE(
      MagicanSidePanelCoordinator::IsCurrentPanelCommit(true, false, true));
  EXPECT_FALSE(
      MagicanSidePanelCoordinator::IsCurrentPanelCommit(true, true, false));
}

TEST(MagicanSidePanelCoordinatorTest, EarSettingsFallbackUsesAdmittedSurface) {
#if BUILDFLAG(IS_MAC)
  EXPECT_EQ(GURL("chrome://magican-settings/#browser"),
            MagicanSidePanelCoordinator::EarSettingsUrlForOrigin(
                GURL(chrome::kPackagedMagicanUiOrigin)));
#else
  const GURL origin(chrome::kPackagedMagicanUiOrigin);
  EXPECT_EQ(origin.Resolve("/everyday-magic"),
            MagicanSidePanelCoordinator::EarSettingsUrlForOrigin(origin));
  EXPECT_FALSE(MagicanSidePanelCoordinator::EarSettingsUrlForOrigin(
                   GURL("https://evil.example"))
                   .is_valid());
#endif
}
#endif

TEST(MagicanSidePanelCoordinatorTest, OfflineUiAllowedOnlyWhenFeatureActive) {
  const GURL ui_origin("http://127.0.0.1:3002");
  const GURL offline("chrome://magican-offline/?target=%2Fthread");

  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      ui_origin, offline, /*allow_offline_ui=*/false));
  EXPECT_TRUE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      ui_origin, offline, /*allow_offline_ui=*/true));
  EXPECT_FALSE(MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
      ui_origin, GURL("chrome://settings"), /*allow_offline_ui=*/true));
}

#if BUILDFLAG(IS_MAC)
TEST(MagicanThreadActionStateTest, StagesAfterSubmitAndTakesOnlyOnce) {
  magican::ThreadActionState state;
  EXPECT_FALSE(state.available());
  EXPECT_FALSE(state.Submit(""));
  EXPECT_FALSE(state.Submit(std::string(16385, 'a')));
  EXPECT_TRUE(state.Submit("Summarize this page"));
  EXPECT_FALSE(state.Submit("Different action"));
  EXPECT_EQ(state.TakePrompt(),
            std::optional<std::string>("Summarize this page"));
  EXPECT_FALSE(state.TakePrompt());
}

TEST(MagicanThreadActionStateTest, LosingTheSourceSampleKeepsSubmittedText) {
  magican::ThreadActionState state;
  state.SetSampling(true);
  EXPECT_TRUE(state.Submit("Teach this workflow"));
  EXPECT_FALSE(state.TakePrompt());
  // The tab switch clears the sample, rather than resetting delivery state.
  state.SetSampling(false);
  EXPECT_EQ(state.TakePrompt(),
            std::optional<std::string>("Teach this workflow"));
}

TEST(MagicanThreadActionStateTest, OnlyItsOwnThreadOpeningCanKeepTheAction) {
  magican::ThreadActionState state;
  EXPECT_FALSE(state.KeepForNavigation(1, true));
  state.StartOpeningThread();
  EXPECT_FALSE(state.KeepForNavigation(2, false));
  EXPECT_TRUE(state.KeepForNavigation(3, true));
  EXPECT_FALSE(state.KeepForNavigation(4, true));
  EXPECT_FALSE(state.WasFailedOpeningNavigation(3, true));
  EXPECT_FALSE(state.WasFailedOpeningNavigation(4, false));
  EXPECT_TRUE(state.WasFailedOpeningNavigation(3, false));
}

TEST(MagicanThreadActionStateTest, PurposeUpdatesMatchTheConfirmedIdAndScope) {
  EXPECT_TRUE(magican::MatchesThreadPurpose("lesson", "owner/desk", "lesson",
                                            "owner/desk"));
  EXPECT_FALSE(magican::MatchesThreadPurpose("lesson", "owner/desk", "other",
                                             "owner/desk"));
  EXPECT_FALSE(magican::MatchesThreadPurpose("lesson", "owner/desk", "lesson",
                                             "owner/other"));
  EXPECT_FALSE(magican::MatchesThreadPurpose(std::nullopt, "owner/desk",
                                             "lesson", "owner/desk"));
}
#endif  // BUILDFLAG(IS_MAC)
