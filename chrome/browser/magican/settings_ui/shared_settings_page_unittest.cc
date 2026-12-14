// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/shared_settings_page.h"

#include <string>

#include "base/command_line.h"
#include "base/test/scoped_command_line.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_feed_first_url.h"
#include "chrome/common/magican_ui_origin.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::settings_ui {
namespace {

constexpr char kPackagedSettings[] =
    "chrome-untrusted://magican-app/settings?embed=1&host=browser&device=Mac";
constexpr char kEngineSettings[] =
    "http://127.0.0.1:3002/settings?embed=1&host=browser&device=Mac";

base::CommandLine* ClearUiOriginSwitches(
    base::test::ScopedCommandLine& command_line) {
  base::CommandLine* process = command_line.GetProcessCommandLine();
  process->RemoveSwitch(switches::kMagicanUiOrigin);
  process->RemoveSwitch(switches::kMagicanUiDevUrl);
  return process;
}

void ExpectSharedSettingsPage(const GURL& page, const GURL& expected) {
  EXPECT_EQ(page, expected);
  EXPECT_EQ(page.path(), "/settings");
  EXPECT_EQ(page.query(), "embed=1&host=browser&device=Mac");
  EXPECT_FALSE(page.has_ref());
  EXPECT_TRUE(page.username().empty());
  EXPECT_TRUE(page.password().empty());
}

TEST(SharedSettingsPageUrlTest, LoopbackEngineOpensThePackagedSettingsPage) {
  base::test::ScopedCommandLine command_line;
  ClearUiOriginSwitches(command_line);
  const GURL page = SharedSettingsPageUrl(GURL(chrome::kMagicianEngineOrigin));
  ExpectSharedSettingsPage(page, GURL(kPackagedSettings));
  EXPECT_NE(page.spec(), kEngineSettings);
  EXPECT_FALSE(page.has_port());
  EXPECT_TRUE(chrome::IsPackagedMagicanUiUrl(page));
}

TEST(SharedSettingsPageUrlTest, OtherLoopbackHostsDoNotOpenTheEnginePort) {
  base::test::ScopedCommandLine command_line;
  ClearUiOriginSwitches(command_line);
  ExpectSharedSettingsPage(
      SharedSettingsPageUrl(GURL("http://127.0.0.1:5173/")),
      GURL(kPackagedSettings));
  ExpectSharedSettingsPage(
      SharedSettingsPageUrl(GURL("http://localhost:3002/")),
      GURL(kPackagedSettings));
  ExpectSharedSettingsPage(SharedSettingsPageUrl(GURL("http://[::1]:3002/api")),
                           GURL(kPackagedSettings));
}

TEST(SharedSettingsPageUrlTest, RemoteHostedOriginKeepsItsOwnSettingsPage) {
  base::test::ScopedCommandLine command_line;
  auto* process = ClearUiOriginSwitches(command_line);
  process->AppendSwitchASCII(switches::kMagicanUiOrigin,
                             "http://127.0.0.1:5173/");
  const GURL page = SharedSettingsPageUrl(
      GURL("https://edge.example:8443/ignored?token=secret#frag"));
  const GURL expected(
      "https://edge.example:8443/settings?embed=1&host=browser&device=Mac");
  ExpectSharedSettingsPage(page, expected);
  EXPECT_EQ(page.host(), "edge.example");
  EXPECT_EQ(page.query().find("token"), std::string::npos);
}

TEST(SharedSettingsPageUrlTest, LanEngineIsNotTreatedAsLoopback) {
  base::test::ScopedCommandLine command_line;
  ClearUiOriginSwitches(command_line);
  ExpectSharedSettingsPage(
      SharedSettingsPageUrl(GURL("http://10.1.2.3:3002/")),
      GURL("http://10.1.2.3:3002/settings?embed=1&host=browser&device=Mac"));
}

TEST(SharedSettingsPageUrlTest, InvalidPreviewFallsBackToThePackagedPage) {
  base::test::ScopedCommandLine command_line;
  auto* process = ClearUiOriginSwitches(command_line);
  process->AppendSwitchASCII(switches::kMagicanUiOrigin,
                             "https://evil.example/");
  ExpectSharedSettingsPage(
      SharedSettingsPageUrl(GURL(chrome::kMagicianEngineOrigin)),
      GURL(kPackagedSettings));
}

TEST(SharedSettingsPageUrlTest, PreviewSwitchWinsForTheLoopbackEngine) {
  base::test::ScopedCommandLine command_line;
  auto* process = ClearUiOriginSwitches(command_line);
  process->AppendSwitchASCII(switches::kMagicanUiOrigin,
                             "http://127.0.0.1:5173/");
#if defined(OFFICIAL_BUILD)
  ExpectSharedSettingsPage(
      SharedSettingsPageUrl(GURL(chrome::kMagicianEngineOrigin)),
      GURL(kPackagedSettings));
#else
  ExpectSharedSettingsPage(
      SharedSettingsPageUrl(GURL("http://127.0.0.1:3002/")),
      GURL("http://127.0.0.1:5173/settings?embed=1&host=browser&device=Mac"));
  ExpectSharedSettingsPage(
      SharedSettingsPageUrl(GURL("https://edge.example/")),
      GURL("https://edge.example/settings?embed=1&host=browser&device=Mac"));
#endif
}

TEST(SharedSettingsPageUrlTest, DevUrlWinsOverTheOriginSwitch) {
  base::test::ScopedCommandLine command_line;
  auto* process = ClearUiOriginSwitches(command_line);
  process->AppendSwitchASCII(switches::kMagicanUiOrigin,
                             "http://127.0.0.1:5173/");
  process->AppendSwitchASCII(switches::kMagicanUiDevUrl,
                             "http://localhost:4173/");
#if defined(OFFICIAL_BUILD)
  ExpectSharedSettingsPage(
      SharedSettingsPageUrl(GURL(chrome::kMagicianEngineOrigin)),
      GURL(kPackagedSettings));
#else
  ExpectSharedSettingsPage(
      SharedSettingsPageUrl(GURL(chrome::kMagicianEngineOrigin)),
      GURL("http://localhost:4173/settings?embed=1&host=browser&device=Mac"));
#endif
}

TEST(SharedSettingsPageUrlTest, OnlyPackagedSetupCanResumeWelcome) {
  EXPECT_TRUE(chrome::IsPackagedWelcomeResumeUrl(
      GURL("chrome-untrusted://magican-app/setup")));
  EXPECT_TRUE(chrome::IsPackagedWelcomeResumeUrl(
      GURL("chrome-untrusted://magican-app/setup?mode=managed")));
  EXPECT_TRUE(chrome::IsPackagedWelcomeResumeUrl(
      GURL("chrome-untrusted://magican-app/setup/?mode=mine")));
  for (const char* refused : {
           "https://magican-app/setup?mode=managed",
           "chrome-untrusted://magican-app.evil/setup?mode=managed",
           "chrome-untrusted://magican-app/setup/other",
           "chrome-untrusted://magican-app/setup?identity=agentmail",
           "chrome-untrusted://magican-app/setup?mode=mine&mode=managed",
       }) {
    EXPECT_FALSE(chrome::IsPackagedWelcomeResumeUrl(GURL(refused))) << refused;
  }
}

TEST(SharedSettingsPageUrlTest, FloorFocusAdmitsFeedAndChatFamilyOnly) {
  // AU1.shell.F7 (focusBar): the packaged page's floor-focus request is
  // admitted on the feed paths and the chat family, nowhere else. The path
  // predicate is origin-independent, so the wrong-origin case exercises the
  // full window gate (IsPackagedMagicanUiUrl + admitted path), matching
  // ForegroundPackagedWindow. The feature gate is separate
  // (PackagedMagicanFloorOwnsChat).
  auto admitted_window = [](const GURL& url) {
    return chrome::IsPackagedMagicanUiUrl(url) &&
           chrome::IsMagicanFloorFocusPath(url);
  };
  for (const char* admitted : {
           "chrome-untrusted://magican-app/",
           "chrome-untrusted://magican-app/chat",
           "chrome-untrusted://magican-app/chat/",
           "chrome-untrusted://magican-app/t/team/chat",
           "chrome-untrusted://magican-app/t/team/chat/",
           "chrome-untrusted://magican-app/home",
           "chrome-untrusted://magican-app/feed",
       }) {
    EXPECT_TRUE(admitted_window(GURL(admitted))) << admitted;
  }
  for (const char* refused : {
           "chrome-untrusted://magican-app/settings",
           "chrome-untrusted://magican-app/vibe",
           "chrome-untrusted://magican-app/thread",
           "chrome-untrusted://magican-app/t/team",
           "chrome-untrusted://magican-app/t/team/other",
           "chrome-untrusted://magican-app/t/team/extra/chat",
           "chrome-untrusted://magican-app/t//chat",
           "https://magican-app/chat",
       }) {
    EXPECT_FALSE(admitted_window(GURL(refused))) << refused;
  }
}

TEST(SharedSettingsPageUrlTest, FeedToChatSameDocumentMoveKeepsFloorAdmission) {
  // AU1.shell.F7: the packaged app is one document. The native feed-first
  // focusBar survives the Feed install and the same-document move to /chat
  // (the welcome copy no longer shadows it), so the frozen host keeps an
  // admission that covers the chat family. The server fallback from the
  // shadowed-settings route remains as defense; this predicate pair is its
  // gate and must hold on every post-transition chat path.
  const GURL feed("chrome-untrusted://magican-app/home");
  EXPECT_TRUE(chrome::IsMagicanFeedPath(feed));
  for (const char* chat : {
           "chrome-untrusted://magican-app/chat",
           "chrome-untrusted://magican-app/t/team/chat",
       }) {
    const GURL url(chat);
    EXPECT_FALSE(chrome::IsMagicanFeedPath(url)) << chat;
    EXPECT_TRUE(chrome::IsMagicanFloorFocusPath(url)) << chat;
  }
}

TEST(SharedSettingsPageUrlTest,
     NativeFocusBarCoversEveryPathTheWelcomeShadowServed) {
  // AU1.shell.F7 r3: the welcome (feed) settings install preserves the
  // feed-first host's native focusBar instead of overwriting it, which is
  // only safe because every path the shadowed settings route used to serve
  // (the feed paths) is also one the native admission admits. Pin that
  // containment so a future feed-path change cannot silently drop a page
  // the preserved native binding no longer reaches.
  for (const char* feed : {
           "chrome-untrusted://magican-app/home",
           "chrome-untrusted://magican-app/home/",
           "chrome-untrusted://magican-app/feed",
           "chrome-untrusted://magican-app/feed/",
       }) {
    const GURL url(feed);
    EXPECT_TRUE(chrome::IsMagicanFeedPath(url)) << feed;
    EXPECT_TRUE(chrome::IsMagicanFloorFocusPath(url)) << feed;
  }
}

TEST(SharedSettingsPageUrlTest, FloorDraftAdmitsDraftBearingChatLinks) {
  // AU1.shell.F7 (openFloorDraft): the draft method is admitted on exactly
  // the focusBar pages. A draft-bearing /chat link keeps its query, so the
  // query must not change the path admission either way.
  auto admitted_window = [](const GURL& url) {
    return chrome::IsPackagedMagicanUiUrl(url) &&
           chrome::IsMagicanFloorFocusPath(url);
  };
  for (const char* admitted : {
           "chrome-untrusted://magican-app/chat?draft=Plan%20my%20week",
           "chrome-untrusted://magican-app/chat?new=1&draft=hi",
           "chrome-untrusted://magican-app/chat/?q=hi",
           "chrome-untrusted://magican-app/chat?session=s1&draft=hi",
           "chrome-untrusted://magican-app/t/team/chat?draft=hi",
           "chrome-untrusted://magican-app/home?draft=hi",
       }) {
    EXPECT_TRUE(admitted_window(GURL(admitted))) << admitted;
  }
  for (const char* refused : {
           "chrome-untrusted://magican-app/settings?draft=hi",
           "chrome-untrusted://magican-app/vibe?draft=hi",
           "chrome-untrusted://magican-app/thread?draft=hi",
           "chrome-untrusted://magican-app/t/team/extra/chat?draft=hi",
           "chrome-untrusted://magican-app.evil/chat?draft=hi",
           "https://magican-app/chat?draft=hi",
       }) {
    EXPECT_FALSE(admitted_window(GURL(refused))) << refused;
  }
}

TEST(SharedSettingsPageUrlTest, FloorDraftCarriesOnlyBoundedWords) {
  // AU1.shell.F7 (openFloorDraft): the renderer, the feed-first document and
  // the composer all apply this check. Words only, at most 8 KiB.
  EXPECT_EQ(chrome::kMaxMagicanFloorDraftBytes, 8u * 1024u);
  EXPECT_TRUE(chrome::IsMagicanFloorDraftText("Plan my week"));
  EXPECT_TRUE(chrome::IsMagicanFloorDraftText("  Summarize this  \n"));
  EXPECT_TRUE(chrome::IsMagicanFloorDraftText("\xC3\xA9t\xC3\xA9"));
  EXPECT_TRUE(chrome::IsMagicanFloorDraftText(
      std::string(chrome::kMaxMagicanFloorDraftBytes, 'a')));

  EXPECT_FALSE(chrome::IsMagicanFloorDraftText(""));
  EXPECT_FALSE(chrome::IsMagicanFloorDraftText(" \t\r\n "));
  // U+3000 IDEOGRAPHIC SPACE only.
  EXPECT_FALSE(chrome::IsMagicanFloorDraftText("\xE3\x80\x80"));
  EXPECT_FALSE(chrome::IsMagicanFloorDraftText(
      std::string(chrome::kMaxMagicanFloorDraftBytes + 1, 'a')));
  EXPECT_FALSE(
      chrome::IsMagicanFloorDraftText(std::string("ask\0more", 8)));
  EXPECT_FALSE(chrome::IsMagicanFloorDraftText("bad \xFF byte"));
}

TEST(SharedSettingsPageUrlTest, FloorDraftAdvertisedOnlyWhereLeaseGrants) {
  // AU1.shell.F7 (openFloorDraft): the page draft rides the Feed-draft lease
  // with no browser-chrome capture. Linux admits its verified profile grant
  // only to native callers, so the lease always refuses a page there and the
  // method must not be advertised. Each platform is named, so this Mac test
  // binary checks the Linux answer too.
  using chrome::MagicanFloorPlatform;
  for (const auto platform :
       {MagicanFloorPlatform::kMac, MagicanFloorPlatform::kLinux,
        MagicanFloorPlatform::kOther}) {
    EXPECT_FALSE(chrome::MagicanFloorDraftAdvertised(platform) &&
                 !chrome::MagicanFloorLeaseAdmitsPageSource(platform))
        << static_cast<int>(platform);
  }
  EXPECT_TRUE(chrome::MagicanFloorDraftAdvertised(MagicanFloorPlatform::kMac));
  EXPECT_FALSE(
      chrome::MagicanFloorDraftAdvertised(MagicanFloorPlatform::kLinux));
  EXPECT_FALSE(
      chrome::MagicanFloorDraftAdvertised(MagicanFloorPlatform::kOther));
  EXPECT_EQ(chrome::MagicanFloorDraftAdvertised(),
            chrome::MagicanFloorDraftAdvertised(
                chrome::kCurrentMagicanFloorPlatform));
}

TEST(SharedSettingsPageUrlTest, MissingEngineDoesNotBecomeThePackagedPage) {
  EXPECT_FALSE(SharedSettingsPageUrl(GURL()).is_valid());
}

}  // namespace
}  // namespace magican::settings_ui
