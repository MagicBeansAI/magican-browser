// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican_thread_admission.h"

#include "base/test/scoped_feature_list.h"
#include "build/build_config.h"
#include "chrome/common/magican_chrome_untrusted_scheme_for_test.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_feed_first_url.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican {
namespace {

TEST(MagicanThreadAdmissionTest, PackagedThreadBelongsToTheFloor) {
  base::test::ScopedFeatureList features;
  features.InitAndDisableFeature(chrome::features::kMagicanComposerBar);
  [[maybe_unused]] ScopedChromeUntrustedAuthorityForTest
      chrome_untrusted_authority;
  // AU2.composer.77: the packaged app floor-owns chat unconditionally, so
  // even with the Composer bar switched off its Thread document is refused.
  // Platforms with no bar keep admitting it for the remaining legacy host.
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  EXPECT_FALSE(IsAdmittedThreadDocument(
      GURL("chrome-untrusted://magican-app/side-panel/thread")));
  EXPECT_FALSE(IsAdmittedThreadDocument(
      GURL("chrome-untrusted://magican-app/side-panel/thread?session=1")));
#else
  EXPECT_TRUE(IsAdmittedThreadDocument(
      GURL("chrome-untrusted://magican-app/side-panel/thread")));
  EXPECT_TRUE(IsAdmittedThreadDocument(
      GURL("chrome-untrusted://magican-app/side-panel/thread?session=1")));
#endif
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
TEST(MagicanThreadAdmissionTest, ThePackagedFloorRetiresTheThreadBinding) {
  base::test::ScopedFeatureList features(chrome::features::kMagicanComposerBar);
  [[maybe_unused]] ScopedChromeUntrustedAuthorityForTest
      chrome_untrusted_authority;
  EXPECT_FALSE(IsAdmittedThreadDocument(
      GURL("chrome-untrusted://magican-app/side-panel/thread?session=1")));
  // AU2.composer.77: the development origin is a floor host while the
  // Composer bar is enabled, so its Thread document is refused too.
  EXPECT_FALSE(IsAdmittedThreadDocument(
      GURL("http://127.0.0.1:3002/side-panel/thread")));
}
#endif

TEST(MagicanThreadAdmissionTest, AdmitsAnHttpThreadDocument) {
  EXPECT_TRUE(
      IsAdmittedThreadDocument(GURL("https://example.com/side-panel/thread")));
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  // The loopback development origin is a floor host while the Composer bar is
  // enabled (default); other HTTP origins stay admitted for the legacy host.
  EXPECT_FALSE(IsAdmittedThreadDocument(
      GURL("http://127.0.0.1:3002/side-panel/thread")));
#else
  EXPECT_TRUE(IsAdmittedThreadDocument(
      GURL("http://127.0.0.1:3002/side-panel/thread")));
#endif
  EXPECT_FALSE(IsAdmittedThreadDocument(GURL("http://127.0.0.1:3002/thread")));
}

TEST(MagicanThreadAdmissionTest, RefusesOtherChromeUntrustedPages) {
  [[maybe_unused]] ScopedChromeUntrustedAuthorityForTest
      chrome_untrusted_authority;
  EXPECT_FALSE(IsAdmittedThreadDocument(
      GURL("chrome-untrusted://magican-app/side-panel")));
  EXPECT_FALSE(IsAdmittedThreadDocument(
      GURL("chrome-untrusted://magican-app/thread")));
  EXPECT_FALSE(IsAdmittedThreadDocument(
      GURL("chrome-untrusted://magican-app/side-panel/thread/")));
  EXPECT_FALSE(IsAdmittedThreadDocument(
      GURL("chrome-untrusted://magican-app/side-panel/thread/extra")));
  EXPECT_FALSE(IsAdmittedThreadDocument(
      GURL("chrome-untrusted://other-host/side-panel/thread")));
  EXPECT_FALSE(IsAdmittedThreadDocument(
      GURL("chrome-untrusted://magican-app:443/side-panel/thread")));
  EXPECT_FALSE(IsAdmittedThreadDocument(GURL("magican://thread")));
}

TEST(MagicanThreadAdmissionTest, RefusesUserinfo) {
  [[maybe_unused]] ScopedChromeUntrustedAuthorityForTest
      chrome_untrusted_authority;
  EXPECT_FALSE(IsAdmittedThreadDocument(
      GURL("chrome-untrusted://user@magican-app/side-panel/thread")));
  EXPECT_FALSE(IsAdmittedThreadDocument(
      GURL("https://user:pass@example.com/side-panel/thread")));
  EXPECT_FALSE(IsAdmittedThreadDocument(GURL()));
}

// RenderFrameCreated constructs ThreadBindings for a Mac or Linux main frame
// in the same commit as these sources. Linux admits only Drop through
// SettingsBindings. ThemeBindings stays inside the Mac guard. DidFinishLoad
// retries TryObserve only after DidCreateScriptContext has stored an admitted
// context. GetBinding returns an empty update when its remote is not connected.
// Those renderer paths were not executed in this slice.

TEST(MagicanThreadAdmissionTest, DropBridgeCanFollowPackagedLoginOnLinux) {
  EXPECT_TRUE(chrome::IsMagicanDropBridgeUrl(
      GURL("chrome-untrusted://magican-app/home")));
  EXPECT_TRUE(chrome::IsMagicanDropBridgeUrl(
      GURL("chrome-untrusted://magican-app/feed/")));
  EXPECT_FALSE(chrome::IsMagicanDropBridgeUrl(
      GURL("chrome-untrusted://magican-app.evil/feed")));
  EXPECT_FALSE(
      chrome::IsMagicanDropBridgeUrl(GURL("http://127.0.0.1:3002/login")));
#if BUILDFLAG(IS_LINUX)
  EXPECT_TRUE(chrome::IsMagicanDropBridgeUrl(
      GURL("chrome-untrusted://magican-app/login")));
#else
  EXPECT_FALSE(chrome::IsMagicanDropBridgeUrl(
      GURL("chrome-untrusted://magican-app/login")));
#endif
}

TEST(MagicanThreadAdmissionTest, InstallFlagsMatchThePlatformGuards) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  EXPECT_TRUE(kInstallThreadBindings);
  EXPECT_TRUE(kInstallSettingsBindings);
#else
  EXPECT_FALSE(kInstallThreadBindings);
  EXPECT_FALSE(kInstallSettingsBindings);
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  EXPECT_TRUE(kInstallThemeBindings);
#else
  EXPECT_FALSE(kInstallThemeBindings);
#endif
}

}  // namespace
}  // namespace magican
