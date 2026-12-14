// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/browser_ui/browser_ui.h"

#include <memory>
#include <string>
#include <string_view>

#include "base/functional/bind.h"
#include "base/strings/strcat.h"
#include "base/test/scoped_feature_list.h"
#include "chrome/browser/magican/browser_ui/everyday_magic_frames.h"
#include "chrome/browser/magican/browser_ui/vibedev_preview_frame.h"
#include "chrome/common/magican_chrome_untrusted_scheme_for_test.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/common/pref_names.h"
#include "chrome/test/base/testing_profile.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_process_host.h"
#include "content/public/test/browser_task_environment.h"
#include "content/public/test/mock_navigation_handle.h"
#include "content/public/test/mock_navigation_throttle_registry.h"
#include "content/public/test/test_renderer_host.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::browser_ui {

TEST(MagicanBrowserUiTest, ResolvesStaticAssetsAndSpaRoutes) {
  EXPECT_EQ("index.html", ResolveAssetPath("home", false));
  EXPECT_EQ("index.html", ResolveAssetPath("today", false));
  EXPECT_EQ("index.html", ResolveAssetPath("thread/sample", false));
  EXPECT_EQ("_app/immutable/entry/start.js",
            ResolveAssetPath("_app/immutable/entry/start.js", true));
  EXPECT_TRUE(ResolveAssetPath("_app/immutable/missing.js", false).empty());
  EXPECT_TRUE(ResolveAssetPath("api/magician/v2/chat", false).empty());
  EXPECT_TRUE(ResolveAssetPath("health", false).empty());
  EXPECT_TRUE(ResolveAssetPath("missing.css", false).empty());
}

TEST(MagicanBrowserUiTest, PreviewRequiresPermissionAndLoopbackOrigin) {
  const GURL bundled(chrome::kPackagedMagicanUiOrigin);
  EXPECT_EQ(bundled, chrome::ResolveMagicanUiOrigin("", true));
  EXPECT_EQ(bundled,
            chrome::ResolveMagicanUiOrigin("http://127.0.0.1:5173", false));
  EXPECT_EQ(GURL("http://127.0.0.1:5173"),
            chrome::ResolveMagicanUiOrigin("http://127.0.0.1:5173", true));
  EXPECT_EQ(bundled,
            chrome::ResolveMagicanUiOrigin("https://preview.example", true));
  EXPECT_EQ(bundled,
            chrome::ResolveMagicanUiOrigin("http://localhost:5173/path", true));
}

namespace {

GURL PackagedUrl(std::string_view path) {
  return GURL(base::StrCat({chrome::kPackagedMagicanUiOrigin, path}));
}

}  // namespace

TEST(MagicanBrowserUiTest, UnissuedStudioPreviewNeverServesAnAppDocument) {
  constexpr std::string_view kPath = "/_magican/vibedev-preview/unissued";
  EXPECT_TRUE(ResolveAssetPath(kPath.substr(1), false).empty());
  EXPECT_TRUE(ResolveAssetPath(kPath.substr(1), true).empty());
  EXPECT_FALSE(ReadVibeDevPreviewFrame(PackagedUrl(kPath), nullptr));
}

using VibeDevPreviewFrameTest = content::RenderViewHostTestHarness;

TEST_F(VibeDevPreviewFrameTest, IssuedDocumentRequiresItsOriginalChildSlot) {
  const ScopedChromeUntrustedAuthorityForTest authority;
  NavigateAndCommit(PackagedUrl("/vibe?project=demo"));
  auto* owner = main_rfh();
  const GURL endpoint("http://localhost:5173/");
  const auto current = base::BindRepeating([] { return true; });
  const GURL frame_url =
      IssueVibeDevPreviewFrame(*owner, endpoint, "demo-generation", current,
                               current);
  ASSERT_TRUE(frame_url.is_valid());
  EXPECT_FALSE(ReadVibeDevPreviewFrame(frame_url, browser_context()));

  content::MockNavigationHandle top_level(frame_url, owner);
  content::MockNavigationThrottleRegistry top_registry(
      &top_level, content::MockNavigationThrottleRegistry::RegistrationMode::kHold);
  MaybeAddVibeDevPreviewFrameThrottle(top_registry);
  ASSERT_EQ(top_registry.throttles().size(), 1u);
  EXPECT_EQ(content::NavigationThrottle::CANCEL_AND_IGNORE,
            top_registry.throttles().front()->WillStartRequest().action());

  auto try_child = [&](const char* name) {
    auto* child = content::RenderFrameHostTester::For(owner)->AppendChild(name);
    content::MockNavigationHandle handle(frame_url, child);
    handle.set_is_in_primary_main_frame(false);
    handle.set_initiator_frame_token(&owner->GetFrameToken());
    handle.set_initiator_process_id(owner->GetProcess()->GetID());
    content::MockNavigationThrottleRegistry registry(
        &handle, content::MockNavigationThrottleRegistry::RegistrationMode::kHold);
    MaybeAddVibeDevPreviewFrameThrottle(registry);
    return registry.throttles().front()->WillStartRequest().action();
  };

  EXPECT_EQ(content::NavigationThrottle::PROCEED, try_child("preview"));
  EXPECT_EQ(content::NavigationThrottle::CANCEL_AND_IGNORE,
            try_child("copy"));
  const auto response = ReadVibeDevPreviewFrame(frame_url, browser_context());
  ASSERT_TRUE(response);
  EXPECT_TRUE(response->body.contains("credentialless"));
  EXPECT_TRUE(response->content_security_policy.contains(
      "frame-src http://localhost:5173;"));
  EXPECT_TRUE(response->content_security_policy.contains(
      "frame-ancestors chrome-untrusted://magican-app;"));
}

TEST(MagicanBrowserUiTest, EverydayMagicFrameRoutesNeverFallBackToSpa) {
  for (const auto path : {"everyday-magic/made-frame",
                          "everyday-magic/made-frame/",
                          "everyday-magic/video-frame",
                          "everyday-magic//video-frame",
                          "//everyday-magic/video-frame",
                          "EVERYDAY-MAGIC/made-frame",
                          "everyday-magic/%6dade-frame",
                          "everyday-magic%2fvideo-frame"}) {
    SCOPED_TRACE(path);
    EXPECT_TRUE(ResolveAssetPath(path, false).empty());
    EXPECT_TRUE(ResolveAssetPath(path, true).empty());
  }
  EXPECT_EQ("index.html", ResolveAssetPath("everyday-magic", false));
  EXPECT_EQ("index.html", ResolveAssetPath("everyday-magic/", false));
  EXPECT_EQ("index.html", ResolveAssetPath("everyday-magic/ear", false));
}

TEST(MagicanBrowserUiTest, DisabledEverydayMagicFramesHaveNoDocument) {
  base::test::ScopedFeatureList features;
  features.InitAndDisableFeature(chrome::features::kMagicanEverydayMagicFrames);
  const ScopedChromeUntrustedAuthorityForTest authority;
  const auto made = PackagedUrl("/everyday-magic/made-frame");
  EXPECT_FALSE(ReadEverydayMagicFrameDocument(made, nullptr));
  EXPECT_FALSE(ReadEverydayMagicFrameDocument(
      PackagedUrl("/everyday-magic/video-frame?v=dQw4w9WgXcQ"), nullptr));
  EXPECT_FALSE(IsEverydayMagicEarChildNavigation(
      PackagedUrl("/everyday-magic/ear"), made, nullptr));
}

// The switch is on and the frames feature is explicitly enabled, which does
// not by itself force frames off. Document shape stays covered.
class EverydayMagicFramesOn : public testing::Test {
 public:
  EverydayMagicFramesOn() {
    features_.InitAndEnableFeature(
        chrome::features::kMagicanEverydayMagicFrames);
    profile_ = std::make_unique<TestingProfile>();
    profile_->GetPrefs()->SetBoolean(prefs::kMagicanEverydayMagicEnabled, true);
  }

 protected:
  TestingProfile* context() { return profile_.get(); }

  content::BrowserTaskEnvironment task_environment_;
  base::test::ScopedFeatureList features_;
  std::unique_ptr<TestingProfile> profile_;
};

TEST_F(EverydayMagicFramesOn, MadeFrameUsesOnlyTheEnginePolicy) {
  const ScopedChromeUntrustedAuthorityForTest authority;
  const auto document = ReadEverydayMagicFrameDocument(
      PackagedUrl("/everyday-magic/made-frame"), context());
  ASSERT_TRUE(document);
  EXPECT_EQ(1798u, document->body.size());
  EXPECT_TRUE(document->body.contains("securitypolicyviolation"));
  EXPECT_TRUE(document->body.contains("b!==\"blob\""));
  EXPECT_FALSE(document->body.contains("loaded"));
  EXPECT_EQ(
      "default-src 'none'; script-src 'unsafe-inline'; style-src "
      "'unsafe-inline'; img-src data: blob:; font-src data:; media-src data: "
      "blob:; frame-src about:; child-src about:; frame-ancestors 'self'; "
      "base-uri 'none'; form-action 'none'",
      document->content_security_policy);

  for (const auto path : {"/everyday-magic/made-frame/",
                          "/everyday-magic/made-frame?",
                          "/everyday-magic/made-frame?x=1",
                          "/everyday-magic/made-frame#",
                          "/everyday-magic/made-frame#ref",
                          "/everyday-magic/%6dade-frame",
                          "/everyday-magic/Made-frame"}) {
    SCOPED_TRACE(path);
    EXPECT_FALSE(ReadEverydayMagicFrameDocument(PackagedUrl(path), context()));
  }
  EXPECT_FALSE(ReadEverydayMagicFrameDocument(
      GURL("http://127.0.0.1:3002/everyday-magic/made-frame"), context()));
  EXPECT_FALSE(ReadEverydayMagicFrameDocument(
      GURL("chrome-untrusted://magican-app:9/everyday-magic/made-frame"),
      context()));
}

TEST_F(EverydayMagicFramesOn, VideoFrameBindsFirstIdAndFreshNonceToItsPolicy) {
  const ScopedChromeUntrustedAuthorityForTest authority;
  const GURL url = PackagedUrl(
      "/everyday-magic/video-frame?x=1&v=dQw4w9WgXcQ&v=ignored");
  const auto document = ReadEverydayMagicFrameDocument(url, context());
  ASSERT_TRUE(document);
  const auto& body = document->body;
  const size_t attribute = body.find("nonce=\"");
  ASSERT_NE(std::string::npos, attribute);
  const std::string nonce = body.substr(attribute + 7, 32);
  ASSERT_EQ(32u, nonce.size());
  EXPECT_EQ(std::string::npos, nonce.find_first_not_of("0123456789abcdef"));
  EXPECT_TRUE(body.contains(base::StrCat({"<style nonce=\"", nonce, "\""})));
  EXPECT_TRUE(body.contains(base::StrCat({"<script nonce=\"", nonce, "\""})));
  EXPECT_TRUE(body.contains("/embed/dQw4w9WgXcQ?enablejsapi=1&origin="));
  EXPECT_FALSE(body.contains("{{"));
  EXPECT_EQ(
      base::StrCat(
          {"default-src 'none'; frame-src https://www.youtube-nocookie.com; "
           "script-src 'nonce-",
           nonce, "'; style-src 'nonce-", nonce,
           "'; frame-ancestors 'self'; base-uri 'none'; form-action 'none'"}),
      document->content_security_policy);
  const auto next = ReadEverydayMagicFrameDocument(url, context());
  ASSERT_TRUE(next);
  EXPECT_NE(document->content_security_policy, next->content_security_policy);

  for (const auto query : {"?x=1", "?v=", "?v=short&v=dQw4w9WgXcQ",
                           "?v=012345678901234567890", "?v=Abc%2D123",
                           "?v=Abc+123", "?v=dQw4w9WgXcQ#ref"}) {
    SCOPED_TRACE(query);
    EXPECT_FALSE(ReadEverydayMagicFrameDocument(
        PackagedUrl(base::StrCat({"/everyday-magic/video-frame", query})),
        context()));
  }
  EXPECT_TRUE(ReadEverydayMagicFrameDocument(
      PackagedUrl("/everyday-magic/video-frame?v=Ab_-12"), context()));
  EXPECT_TRUE(ReadEverydayMagicFrameDocument(
      PackagedUrl("/everyday-magic/video-frame?v=01234567890123456789"),
      context()));
}

TEST_F(EverydayMagicFramesOn, EarChildPolicyRequiresExactParentChildPairs) {
  const ScopedChromeUntrustedAuthorityForTest authority;
  const GURL ear = PackagedUrl("/everyday-magic/ear");
  const GURL made = PackagedUrl("/everyday-magic/made-frame");
  const GURL video = PackagedUrl("/everyday-magic/video-frame?v=dQw4w9WgXcQ");
  const GURL srcdoc("about:srcdoc");
  const GURL player(
      "https://www.youtube-nocookie.com/embed/dQw4w9WgXcQ?"
      "enablejsapi=1&origin=chrome-untrusted%3A%2F%2Fmagican-app");

  EXPECT_TRUE(IsEverydayMagicEarChildNavigation(ear, made, context()));
  EXPECT_TRUE(IsEverydayMagicEarChildNavigation(ear, video, context()));
  EXPECT_TRUE(IsEverydayMagicEarChildNavigation(made, srcdoc, context()));
  EXPECT_TRUE(IsEverydayMagicEarChildNavigation(video, player, context()));
  EXPECT_TRUE(IsEverydayMagicEarChildNavigation(
      video,
      GURL("https://www.youtube-nocookie.com/embed/dQw4w9WgXcQ?"
           "origin=chrome-untrusted%3A%2F%2Fmagican-app&enablejsapi=1"),
      context()));

  for (const GURL& parent : {ear, made, video, srcdoc, player}) {
    SCOPED_TRACE(parent.spec());
    EXPECT_FALSE(IsEverydayMagicEarChildNavigation(
        parent, GURL("about:blank"), context()));
  }
  EXPECT_FALSE(IsEverydayMagicEarChildNavigation(ear, player, context()));
  EXPECT_FALSE(IsEverydayMagicEarChildNavigation(ear, srcdoc, context()));
  EXPECT_FALSE(IsEverydayMagicEarChildNavigation(made, video, context()));
  EXPECT_FALSE(IsEverydayMagicEarChildNavigation(
      made, GURL("about:srcdoc#x"), context()));
  EXPECT_FALSE(IsEverydayMagicEarChildNavigation(srcdoc, made, context()));
  EXPECT_FALSE(IsEverydayMagicEarChildNavigation(player, player, context()));
  EXPECT_FALSE(IsEverydayMagicEarChildNavigation(
      PackagedUrl("/everyday-magic/video-frame?v=another"), player, context()));
  EXPECT_FALSE(IsEverydayMagicEarChildNavigation(
      video, GURL(player.spec() + "&autoplay=1"), context()));
  EXPECT_FALSE(IsEverydayMagicEarChildNavigation(
      video, GURL(player.spec() + "#autoplay"), context()));
}

}  // namespace magican::browser_ui
