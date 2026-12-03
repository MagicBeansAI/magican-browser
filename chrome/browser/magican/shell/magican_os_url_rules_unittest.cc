// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_os_url_rules.h"

#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::shell {
namespace {

OsUrlRoute Route(const char* url) {
  return ClassifyOsUrl(GURL(url));
}

TEST(MagicanOsUrlRulesTest, OtherSchemesAreNotMagican) {
  EXPECT_EQ(Route("https://example.com/"), OsUrlRoute::kNotMagican);
  EXPECT_EQ(Route("magican-desktop://connect/"), OsUrlRoute::kNotMagican);
  EXPECT_EQ(Route("mailto:a@example.com"), OsUrlRoute::kNotMagican);
}

TEST(MagicanOsUrlRulesTest, QuickAutomateMatchesTheDesktopAction) {
  EXPECT_EQ(Route(kQuickAutomateUrl), OsUrlRoute::kQuickAutomate);
  EXPECT_EQ(Route("magican://quick-automate/"), OsUrlRoute::kQuickAutomate);
  EXPECT_EQ(Route("magican:///quick-automate"), OsUrlRoute::kQuickAutomate);
}

TEST(MagicanOsUrlRulesTest, QuickAutomateTakesNoQueryOrFragment) {
  // A query could carry a request that the box would not understand; it is
  // opened as the UI page it names instead.
  EXPECT_EQ(Route("magican://quick-automate?x=1"), OsUrlRoute::kUiTab);
  EXPECT_EQ(Route("magican://quick-automate#x"), OsUrlRoute::kUiTab);
  EXPECT_EQ(Route("magican://quick-automate/more"), OsUrlRoute::kUiTab);
}

TEST(MagicanOsUrlRulesTest, SettingsMatchesTheDesktopActionAndOpensATab) {
  EXPECT_EQ(Route("magican:///settings"), OsUrlRoute::kUiTab);
  EXPECT_EQ(Route("magican://settings"), OsUrlRoute::kUiTab);
  EXPECT_EQ(Route("magican://settings/setup"), OsUrlRoute::kUiTab);
}

TEST(MagicanOsUrlRulesTest, AttentionAndApprovalsOpenTheAttentionWindow) {
  EXPECT_EQ(Route("magican://attention"), OsUrlRoute::kAttention);
  EXPECT_EQ(Route("magican://attention?attention_item=abc"),
            OsUrlRoute::kAttention);
  EXPECT_EQ(Route("magican://approvals?approval_id=1"),
            OsUrlRoute::kAttention);
  EXPECT_EQ(Route("magican:///approvals"), OsUrlRoute::kAttention);
}

TEST(MagicanOsUrlRulesTest, DesktopLinksAreRecognised) {
  EXPECT_EQ(Route("magican://connect/?kind=desktop"),
            OsUrlRoute::kDesktopLink);
  EXPECT_EQ(Route("magican://android-observation"), OsUrlRoute::kDesktopLink);
}

TEST(MagicanOsUrlRulesTest, OtherUiPathsAreTabs) {
  EXPECT_EQ(Route("magican://home"), OsUrlRoute::kUiTab);
  EXPECT_EQ(Route("magican://t/thread-1"), OsUrlRoute::kUiTab);
  EXPECT_EQ(Route("magican:///tasks"), OsUrlRoute::kUiTab);
}

}  // namespace
}  // namespace magican::shell
