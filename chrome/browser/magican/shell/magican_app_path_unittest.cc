// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_app_path.h"

#include <optional>
#include <string>
#include <string_view>

#include "base/test/scoped_feature_list.h"
#include "build/build_config.h"
#include "chrome/browser/magican_url.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "ui/base/window_open_disposition.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::shell {
namespace {

using Kind = AppDestination::Kind;
using std::string_view_literals::operator""sv;

// The URL ResolveAppPath sends `path` to, or "refused".
std::string AttentionUrlFor(std::string_view path) {
  std::optional<AppDestination> destination = ResolveAppPath(path);
  if (!destination) {
    return "refused";
  }
  return destination->kind == Kind::kAttentionWindow ? destination->url.spec()
                                                     : "tab";
}

std::string TabUrlFor(std::string_view path) {
  std::optional<AppDestination> destination = ResolveAppPath(path);
  if (!destination) {
    return "refused";
  }
  return destination->kind == Kind::kTab ? destination->url.spec()
                                         : "attention";
}

TEST(MagicanAppPathTest, AttentionPathsOpenTheAttentionWindow) {
  EXPECT_EQ(AttentionUrlFor("/attention"),
            "magican://attention?native_attention=1");
  EXPECT_EQ(AttentionUrlFor("attention/"),
            "magican://attention?native_attention=1");
  EXPECT_EQ(AttentionUrlFor("  /attention//  "),
            "magican://attention?native_attention=1");
  EXPECT_EQ(AttentionUrlFor("/approvals"),
            "magican://attention?native_attention=1");
  EXPECT_EQ(AttentionUrlFor("/attention#ignored"),
            "magican://attention?native_attention=1");
}

TEST(MagicanAppPathTest, AttentionItemFollowsUnifiedUiKeyOrder) {
  EXPECT_EQ(AttentionUrlFor("/attention?attention=1&attention_item=pause%2F7"),
            "magican://attention?native_attention=1&attention_item=pause%2F7");
  EXPECT_EQ(AttentionUrlFor("/approvals?approval_id=approval-4"),
            "magican://attention?native_attention=1&attention_item=approval-4");
  // An empty value falls through to the next key.
  EXPECT_EQ(AttentionUrlFor(
                "/approvals?attention_item=&approval_id=approval-after-empty"),
            "magican://attention?native_attention=1"
            "&attention_item=approval-after-empty");
  // attention_item wins over earlier legacy keys, as URLSearchParams.get()
  // is asked for it first.
  EXPECT_EQ(
      AttentionUrlFor("/attention?correlation_id=first&attention_item=second"),
      "magican://attention?native_attention=1&attention_item=second");
  // Only the first occurrence of a key counts.
  EXPECT_EQ(AttentionUrlFor("/attention?attention_item=&attention_item=x"),
            "magican://attention?native_attention=1");
  EXPECT_EQ(AttentionUrlFor("/attention?correlation_id=%20%20trimmed%20"),
            "magican://attention?native_attention=1&attention_item=trimmed");
}

TEST(MagicanAppPathTest, AttentionItemIsPercentEncoded) {
  EXPECT_EQ(
      AttentionUrlFor("/attention?correlation_id=question%20with%20unicode-"
                      "%E2%9C%93#ignored"),
      "magican://attention?native_attention=1"
      "&attention_item=question%20with%20unicode-%E2%9C%93");
  EXPECT_EQ(AttentionUrlFor("/attention?attention_item=a+b"),
            "magican://attention?native_attention=1&attention_item=a%20b");
  EXPECT_EQ(AttentionWindowUrl("pause/id with spaces").spec(),
            "magican://attention?native_attention=1"
            "&attention_item=pause%2Fid%20with%20spaces");
  EXPECT_EQ(AttentionWindowUrl("question-\xE2\x9C\x93&next=wrong").spec(),
            "magican://attention?native_attention=1"
            "&attention_item=question-%E2%9C%93%26next%3Dwrong");
  EXPECT_EQ(AttentionWindowUrl("A-z_0.9~").spec(),
            "magican://attention?native_attention=1&attention_item=A-z_0.9~");
  EXPECT_EQ(AttentionWindowUrl("  ").spec(),
            "magican://attention?native_attention=1");
}

TEST(MagicanAppPathTest, OtherPathsOpenInATab) {
  EXPECT_EQ(TabUrlFor("/home"), "magican://feed");
  EXPECT_EQ(TabUrlFor("/chat"), "magican://chat");
  EXPECT_EQ(TabUrlFor("settings/model-routing"),
            "magican://settings/model-routing");
  EXPECT_EQ(TabUrlFor("/t/thread-7?panel=details#notes"),
            "magican://t/thread-7?panel=details#notes");
  EXPECT_EQ(TabUrlFor("/attention-history"), "magican://attention-history");
  EXPECT_EQ(TabUrlFor("/Attention"), "magican:///Attention");
  EXPECT_EQ(TabUrlFor("/users/@me"), "magican://users/@me");
  EXPECT_EQ(TabUrlFor("/a b"), "magican:///a%20b");
  // The alias opens Home for the root.
  EXPECT_EQ(TabUrlFor(""), "magican://feed");
  EXPECT_EQ(TabUrlFor("/"), "magican://feed");
  EXPECT_EQ(TabUrlFor("/drops"), "magican://feed");
  EXPECT_EQ(TabUrlFor("/feed?view=recent#item"),
            "magican://feed?view=recent#item");
}

// The tray's View Logs… opens ViewLogsUrl() in a tab (OpenInTab). With the
// engine down it must still open: This Mac, which the browser serves, not a
// page on the engine's UI origin as web Settings was (X1 r1 Important).
TEST(MagicanAppPathTest, ViewLogsOpensThisMacWithTheEngineDown) {
  const GURL url = ViewLogsUrl();
  ASSERT_TRUE(url.is_valid());
  EXPECT_EQ(url.spec(), "chrome://magican-settings/");
  // The URL settings_ui serves as This Mac (IsLocalSettingsUrl): the bare
  // root of chrome://magican-settings.
  EXPECT_TRUE(url.SchemeIs("chrome"));
  EXPECT_EQ(url.host(), "magican-settings");
  EXPECT_EQ(url.path(), "/");
  EXPECT_FALSE(url.has_query());
  EXPECT_FALSE(url.has_ref());
  // Nothing the engine serves: not the magican:// alias onto the UI origin,
  // not web Settings, and not the UI origin itself.
  EXPECT_FALSE(url.SchemeIs("magican"));
  EXPECT_FALSE(url.SchemeIsHTTPOrHTTPS());
  EXPECT_NE(url, GURL("magican://settings"));
  const std::optional<AppDestination> web_settings =
      ResolveAppPath("/settings");
  ASSERT_TRUE(web_settings);
  EXPECT_NE(url, web_settings->url);
  EXPECT_FALSE(url::IsSameOriginWith(url, chrome::ResolveMagicanUiOrigin("")));
}

TEST(MagicanAppPathTest, RefusesAnythingButAUiRelativePath) {
  constexpr std::string_view kRefused[] = {
      "https://evil.test/attention",
      "http:/attention",
      "javascript:alert(1)",
      "mailto:someone@evil.test",
      "user:secret@evil.test/home",
      "//evil.test/home",
      "///evil.test/home",
      "/\\evil.test/home",
      "\\\\evil.test\\home",
      "/..//evil.test/home",
      "/home\n",
      "/home\r\nX-Header: 1",
      "/att\tention",
      "/home\x7f",
      "/home\0x"sv,
  };
  for (std::string_view path : kRefused) {
    EXPECT_FALSE(ResolveAppPath(path).has_value()) << path;
  }
  EXPECT_FALSE(
      ResolveAppPath(std::string(kMaxAppPathLength + 1, 'a')).has_value());
  EXPECT_TRUE(ResolveAppPath(std::string(kMaxAppPathLength, 'a')).has_value());
}

TEST(MagicanAppPathTest, LiveWorkOpensTheNotchPanelAndSelectedWorkItem) {
  const std::string base =
      "magican://notch-runs?native_attention=1&notch_attention=1";
  EXPECT_EQ(LiveWorkWindowUrl("").spec(), base);
  EXPECT_EQ(LiveWorkWindowUrl("work-17").spec(), base + "&item=work-17");
  EXPECT_EQ(LiveWorkWindowUrl("run:task_a&b").spec(),
            base + "&item=run%3Atask_a%26b");
  EXPECT_EQ(LiveWorkWindowUrl("task:task_9").spec(),
            base + "&item=task%3Atask_9");
  EXPECT_EQ(LiveWorkWindowUrl("crew:team_4").spec(),
            base + "&item=crew%3Ateam_4");
  // Public deep links and ordinary helper opens still use the browser tab.
  EXPECT_EQ(
      AttentionUrlFor("/notch-runs?native_attention=1&notch_attention=1"),
      "tab");
}

TEST(MagicanAppPathTest, LiveWorkDrawerStaysOnItsOwnOriginAndRoute) {
  const GURL packaged(chrome::kPackagedMagicanUiOrigin);
  const GURL preview("http://127.0.0.1:5173");
  const std::string route = "/notch-runs?native_attention=1&notch_attention=1";
  EXPECT_TRUE(IsLiveWorkWindowUrl(packaged.Resolve(route), packaged));
  EXPECT_TRUE(IsLiveWorkWindowUrl(preview.Resolve(route), preview));
  EXPECT_FALSE(IsLiveWorkWindowUrl(preview.Resolve(route), packaged));
  EXPECT_FALSE(IsLiveWorkWindowUrl(packaged.Resolve("/notch-runs"), packaged));
  EXPECT_FALSE(IsLiveWorkWindowUrl(
      packaged.Resolve("/notch-runs?native_attention=1"), packaged));
  EXPECT_FALSE(IsLiveWorkWindowUrl(
      packaged.Resolve("/notch-runs?notch_attention=1"), packaged));
  EXPECT_FALSE(IsLiveWorkWindowUrl(
      packaged.Resolve("/coding-runs?native_attention=1&notch_attention=1"),
      packaged));
  EXPECT_FALSE(IsLiveWorkWindowUrl(
      packaged.Resolve("/attention?native_attention=1&notch_attention=1"),
      packaged));
}

TEST(MagicanAppPathTest, IsAttentionPath) {
  EXPECT_TRUE(IsAttentionPath(GURL("http://127.0.0.1:3002/attention")));
  EXPECT_TRUE(IsAttentionPath(GURL("https://localhost/attention/?x=1")));
  EXPECT_TRUE(IsAttentionPath(GURL("http://127.0.0.1:3002/approvals//")));
  EXPECT_FALSE(IsAttentionPath(GURL("http://127.0.0.1:3002/")));
  EXPECT_FALSE(IsAttentionPath(GURL("http://127.0.0.1:3002/attention/x")));
  EXPECT_FALSE(IsAttentionPath(GURL("http://127.0.0.1:3002/attentions")));
  EXPECT_FALSE(IsAttentionPath(GURL("magican://attention")));
  EXPECT_FALSE(IsAttentionPath(GURL("file:///attention")));
}

TEST(MagicanAppPathTest, AppPathFromDeepLink) {
  EXPECT_EQ(AppPathFromDeepLink(GURL("magican://attention?attention=1"
                                     "&attention_item=pause%2F7#current")),
            "/attention?attention=1&attention_item=pause%2F7#current");
  EXPECT_EQ(AppPathFromDeepLink(GURL("magican:///tasks?selected=task-4")),
            "/tasks?selected=task-4");
  EXPECT_EQ(AppPathFromDeepLink(GURL("magican://t/thread-7")), "/t/thread-7");
  EXPECT_EQ(AppPathFromDeepLink(GURL("magican://approvals?approval_id=a")),
            "/approvals?approval_id=a");
  EXPECT_EQ(AppPathFromDeepLink(GURL("magican://")), "/home");
  EXPECT_EQ(AppPathFromDeepLink(GURL("magican:///?x=1")), "/home?x=1");
  EXPECT_FALSE(AppPathFromDeepLink(GURL("https://evil.test/attention")));
  EXPECT_FALSE(AppPathFromDeepLink(GURL()));

  // A deep link to an attention route lands in the attention window.
  std::optional<AppDestination> destination = ResolveAppPath(
      *AppPathFromDeepLink(GURL("magican://approvals?approval_id=a")));
  ASSERT_TRUE(destination);
  EXPECT_EQ(destination->kind, Kind::kAttentionWindow);
  EXPECT_EQ(destination->url.spec(),
            "magican://attention?native_attention=1&attention_item=a");
}

TEST(MagicanAppPathTest, ComputeAttentionWindowBounds) {
  const gfx::Size frame(0, 28);
  // The default page size plus the frame, centred.
  EXPECT_EQ(ComputeAttentionWindowBounds(gfx::Rect(0, 25, 1920, 1055), frame),
            gfx::Rect(550, 158, 820, 788));
  // A secondary display left of and above the primary one.
  EXPECT_EQ(
      ComputeAttentionWindowBounds(gfx::Rect(-1440, -900, 1440, 875), frame),
      gfx::Rect(-1130, -857, 820, 788));
  // A short display shrinks the page, not below its minimum.
  EXPECT_EQ(ComputeAttentionWindowBounds(gfx::Rect(0, 0, 1280, 700), frame),
            gfx::Rect(230, 0, 820, 700));
  EXPECT_EQ(ComputeAttentionWindowBounds(gfx::Rect(10, 20, 500, 400), frame),
            gfx::Rect(10, 20, 620, 588));
  EXPECT_EQ(
      ComputeAttentionWindowBounds(gfx::Rect(0, 0, 1000, 1000), gfx::Size()),
      gfx::Rect(90, 120, 820, 760));
}

TEST(MagicanAppPathTest, NotchRunsPanelFitsBesideTheEar) {
  const gfx::Rect display(-1440, -900, 1440, 875);
  const gfx::Rect panel = ComputeAttentionWindowBounds(
      display, gfx::Size(0, 28), kNotchRunsPageSize, kNotchRunsPageMinSize);
  EXPECT_EQ(panel.size(), gfx::Size(400, 558));
  EXPECT_EQ(AnchorNotchRunsWindow(panel, display, gfx::Point(0, -840)),
            gfx::Rect(-448, -840, 400, 558));
  EXPECT_EQ(AnchorNotchRunsWindow(panel, display, gfx::Point(-1400, -80)),
            gfx::Rect(-1392, -583, 400, 558));
}

TEST(MagicanAppPathTest, DecideAttentionDeepLink) {
  // Warm: the shell has its profile, whether or not startup has finished.
  EXPECT_EQ(DecideAttentionDeepLink(/*shell_has_profile=*/true,
                                    /*browser_startup_complete=*/true),
            AttentionDeepLinkAction::kOpen);
  EXPECT_EQ(DecideAttentionDeepLink(/*shell_has_profile=*/true,
                                    /*browser_startup_complete=*/false),
            AttentionDeepLinkAction::kOpen);
  // Cold: held until the shell starts or startup ends.
  EXPECT_EQ(DecideAttentionDeepLink(/*shell_has_profile=*/false,
                                    /*browser_startup_complete=*/false),
            AttentionDeepLinkAction::kHold);
  // No eligible profile after startup: a tab, as before.
  EXPECT_EQ(DecideAttentionDeepLink(/*shell_has_profile=*/false,
                                    /*browser_startup_complete=*/true),
            AttentionDeepLinkAction::kOpenInTab);
}

TEST(MagicanAppPathTest, MayRaiseTabOnLeave) {
  // The user is with the window: any leave may raise a tab.
  EXPECT_TRUE(MayRaiseTabOnLeave(/*user_with_window=*/true, std::nullopt, 7));
  EXPECT_TRUE(MayRaiseTabOnLeave(/*user_with_window=*/true, 3, 7));
  // The request's own load leaving (a server redirect to /login) while its
  // exception stands, even though the window is not active.
  EXPECT_TRUE(MayRaiseTabOnLeave(/*user_with_window=*/false, 7, 7));
  // Any other navigation of a window the user is not with: never.
  EXPECT_FALSE(MayRaiseTabOnLeave(/*user_with_window=*/false, 3, 7));
  // No exception: it lapsed, the load committed, or the window closed.
  EXPECT_FALSE(MayRaiseTabOnLeave(/*user_with_window=*/false, std::nullopt, 7));
}

// What DecideAttentionHandOff() does with a request: "shown" (opens and
// brings the window forward), "bg" (opens without showing it) or "dropped".
// It never changes the disposition.
std::string HandOffFor(WindowOpenDisposition requested,
                       bool user_gesture,
                       bool user_with_window) {
  std::optional<AttentionHandOff> hand_off =
      DecideAttentionHandOff(requested, user_gesture, user_with_window);
  if (!hand_off) {
    return "dropped";
  }
  EXPECT_EQ(hand_off->disposition, requested);
  return hand_off->show_window ? "shown" : "bg";
}

TEST(MagicanAppPathTest, DecideAttentionHandOff) {
  using enum ui::mojom::WindowOpenDisposition;
  // A user click at the window keeps what it asked for.
  EXPECT_EQ(HandOffFor(kNewForegroundTab, true, true), "shown");
  EXPECT_EQ(HandOffFor(kNewBackgroundTab, true, true), "bg");
  EXPECT_EQ(HandOffFor(kNewPopup, true, true), "shown");
  EXPECT_EQ(HandOffFor(kNewWindow, true, true), "shown");
  // No gesture (a script on a timer), or no user at the window (closed,
  // hidden, in the background): nothing opens.
  for (WindowOpenDisposition disposition :
       {kNewForegroundTab, kNewBackgroundTab, kNewPopup, kNewWindow}) {
    EXPECT_EQ(HandOffFor(disposition, false, true), "dropped");
    EXPECT_EQ(HandOffFor(disposition, true, false), "dropped");
    EXPECT_EQ(HandOffFor(disposition, false, false), "dropped");
  }
  // Not a new tab or window, even from a user click.
  for (WindowOpenDisposition disposition :
       {kUnknown, kCurrentTab, kSingletonTab, kSaveToDisk, kOffTheRecord,
        kIgnoreAction, kSwitchToTab, kNewPictureInPicture, kNewSplitView}) {
    EXPECT_EQ(HandOffFor(disposition, true, true), "dropped");
  }
}

TEST(MagicanAppPathTest, DecideAttentionPopupCheck) {
  using enum AttentionPopupCheck;
  // The arguments: popup_blocking_disabled, site_allows_popups, user_gesture,
  // trusted_event.
  // --disable-popup-blocking, or the site's popup setting at Allow: Chrome
  // opens everything, even what the abusive-popup blocker would stop.
  for (bool user_gesture : {false, true}) {
    for (bool trusted_event : {false, true}) {
      EXPECT_EQ(
          DecideAttentionPopupCheck(true, false, user_gesture, trusted_event),
          kAllow);
      EXPECT_EQ(
          DecideAttentionPopupCheck(false, true, user_gesture, trusted_event),
          kAllow);
    }
  }
  // Otherwise no gesture blocks it, trusted event or not.
  EXPECT_EQ(DecideAttentionPopupCheck(false, false, false, false), kBlock);
  EXPECT_EQ(DecideAttentionPopupCheck(false, false, false, true), kBlock);
  // A gestured link the user really clicked opens.
  EXPECT_EQ(DecideAttentionPopupCheck(false, false, true, true), kAllow);
  // A gestured window.open(), or a link from a script's synthetic event: the
  // abusive-popup blocker decides.
  EXPECT_EQ(DecideAttentionPopupCheck(false, false, true, false),
            kAskAbusiveBlocker);
}

TEST(MagicanAppPathTest, KeptDropConversationIdIsADropRowNotASession) {
  // The engine lists a kept Drop's Loom row as "drop:" plus the Drop id.
  EXPECT_EQ(chrome::KeptDropIdFromConversationId("drop:today:delivered:d1"),
            "today:delivered:d1");
  EXPECT_EQ(chrome::KeptDropIdFromConversationId("drop:d1"), "d1");
  // A chat session id, an empty Drop id and other prefixes are not Drop rows.
  EXPECT_EQ(chrome::KeptDropIdFromConversationId("chat-1"), "");
  EXPECT_EQ(chrome::KeptDropIdFromConversationId("drop:"), "");
  EXPECT_EQ(chrome::KeptDropIdFromConversationId("Drop:d1"), "");
  EXPECT_EQ(chrome::KeptDropIdFromConversationId("xdrop:d1"), "");
  EXPECT_EQ(chrome::KeptDropIdFromConversationId(""), "");
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
TEST(MagicanAppPathTest, LegacyThreadAliasesOpenChat) {
  base::test::ScopedFeatureList features(chrome::features::kMagicanComposerBar);
  const GURL origin(chrome::kPackagedMagicanUiOrigin);
  const GURL preview("http://localhost:5173");

  for (const char* alias :
       {"magican://thread?thread=sample&session=one#note",
        "magican://thread/?thread=sample&session=one#note",
        "magican://side-panel/thread?thread=sample&session=one#note",
        "magican://side-panel/thread/?thread=sample&session=one#note"}) {
    const GURL url(alias);
    EXPECT_EQ(chrome::MagicanAppDestinationForAlias(url, origin),
              origin.Resolve("/chat?thread=sample&session=one#note"));
    EXPECT_EQ(chrome::MagicanAppDestinationForAlias(url, preview),
              preview.Resolve("/chat?thread=sample&session=one#note"));
  }
  EXPECT_EQ(chrome::MagicanAppDestinationForAlias(
                GURL("magican://side-panel/threading"), origin),
            origin.Resolve("/side-panel/threading"));
}

TEST(MagicanAppPathTest, RetiredThreadAddressesOpenChat) {
  base::test::ScopedFeatureList features(chrome::features::kMagicanComposerBar);
  const GURL origin(chrome::kPackagedMagicanUiOrigin);
  for (const char* path :
       {"/thread", "/side-panel/thread", "/side-panel/%74hread/"}) {
    const GURL url =
        origin.Resolve(std::string(path) + "?thread=sample&session=one#note");
    EXPECT_EQ(chrome::RetiredThreadDestination(url, origin),
              origin.Resolve("/chat?thread=sample&session=one#note"));
  }
  for (const char* path :
       {"/side-panel%2Fthread", "/side-panel/threading", "/chat?session=one"}) {
    EXPECT_FALSE(chrome::RetiredThreadDestination(origin.Resolve(path), origin)
                     .is_valid());
  }
  const GURL preview("http://localhost:5173");
  const GURL preview_thread =
      preview.Resolve("/side-panel/thread?thread=sample&session=one#note");
  EXPECT_EQ(chrome::RetiredThreadDestination(preview_thread, preview),
            preview.Resolve("/chat?thread=sample&session=one#note"));
  EXPECT_FALSE(
      chrome::RetiredThreadDestination(preview_thread, origin).is_valid());
  EXPECT_FALSE(chrome::RetiredThreadDestination(
                   GURL("https://example.com/side-panel/thread"), preview)
                   .is_valid());
}

TEST(MagicanAppPathTest, DisabledFloorOpensTheFullChatPage) {
  base::test::ScopedFeatureList features;
  features.InitAndDisableFeature(chrome::features::kMagicanComposerBar);
  const GURL origin(chrome::kPackagedMagicanUiOrigin);
  EXPECT_EQ(chrome::MagicanAppDestinationForAlias(
                GURL("magican://side-panel/thread?session=one"), origin),
            origin.Resolve("/chat?session=one"));
  const GURL preview("http://localhost:5173");
  EXPECT_EQ(chrome::RetiredThreadDestination(
                preview.Resolve("/side-panel/thread?session=one"), preview),
            preview.Resolve("/chat?session=one"));
}
#endif

TEST(MagicanAppPathTest, KeptDropOpensTheFeedDeepLink) {
  // The same route as the web Back to the Drop link:
  // /home?view=drops&feed_item=<Drop id>, as the public Feed alias.
  const GURL url = chrome::MagicanFeedDropUrl("today:delivered:d1");
  EXPECT_EQ(url.spec(),
            "magican://feed?view=drops&feed_item=today%3Adelivered%3Ad1");
  EXPECT_TRUE(chrome::IsMagicanFeedTabUrl(url));
  EXPECT_EQ(chrome::MagicanAppPathForAlias(url), "/feed");
  // Reserved characters in a Drop id cannot add or end query members.
  EXPECT_EQ(chrome::MagicanFeedDropUrl("a&b=c#d").query(),
            "view=drops&feed_item=a%26b%3Dc%23d");
  EXPECT_FALSE(chrome::MagicanFeedDropUrl("").is_valid());
}

}  // namespace
}  // namespace magican::shell
