// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/common/importer/chromium_browser_registry.h"

#include <set>
#include <string>

#include "base/files/file_path.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace importer {
namespace {

TEST(ChromiumBrowserRegistryTest, IdsAreUniqueAndRowsComplete) {
  std::set<std::string_view> ids;
  for (const ChromiumBrowserInfo& browser : GetAllChromiumBrowsers()) {
    EXPECT_TRUE(ids.insert(browser.id).second) << browser.id;
    EXPECT_FALSE(browser.display_name.empty()) << browser.id;
    EXPECT_FALSE(browser.user_data_dir.empty()) << browser.id;
    EXPECT_FALSE(browser.bundle_id.empty()) << browser.id;
    EXPECT_FALSE(browser.keychain_service.empty()) << browser.id;
    EXPECT_FALSE(browser.keychain_account.empty()) << browser.id;
  }
}

TEST(ChromiumBrowserRegistryTest, UnconfirmedRowsHiddenByDefault) {
  bool saw_dia = false;
  for (const ChromiumBrowserInfo* browser : GetChromiumBrowsers(false)) {
    EXPECT_TRUE(browser->paths_confirmed) << browser->id;
    saw_dia |= browser->id == "dia";
  }
  EXPECT_FALSE(saw_dia);

  saw_dia = false;
  for (const ChromiumBrowserInfo* browser : GetChromiumBrowsers(true)) {
    saw_dia |= browser->id == "dia";
  }
  EXPECT_TRUE(saw_dia);
  EXPECT_EQ(GetAllChromiumBrowsers().size(), GetChromiumBrowsers(true).size());
}

TEST(ChromiumBrowserRegistryTest, KnownRows) {
  const ChromiumBrowserInfo* chrome = FindChromiumBrowser("chrome");
  ASSERT_TRUE(chrome);
  EXPECT_EQ("Chrome Safe Storage", chrome->keychain_service);
  EXPECT_EQ("Chrome", chrome->keychain_account);
  EXPECT_EQ(ChromiumProfileLayout::kStandard, chrome->layout);

  const ChromiumBrowserInfo* opera = FindChromiumBrowser("opera");
  ASSERT_TRUE(opera);
  EXPECT_EQ(ChromiumProfileLayout::kOperaFlat, opera->layout);

  const ChromiumBrowserInfo* arc = FindChromiumBrowser("arc");
  ASSERT_TRUE(arc);
  EXPECT_EQ("Arc/User Data", arc->user_data_dir);

  const ChromiumBrowserInfo* dia = FindChromiumBrowser("dia");
  ASSERT_TRUE(dia);
  EXPECT_FALSE(dia->paths_confirmed);

  EXPECT_FALSE(FindChromiumBrowser("netscape"));
}

TEST(ChromiumBrowserRegistryTest, UserDataDirUnderRoot) {
  const base::FilePath root(FILE_PATH_LITERAL("/fixture-root"));
  const ChromiumBrowserInfo* brave = FindChromiumBrowser("brave");
  ASSERT_TRUE(brave);
  EXPECT_EQ(root.AppendASCII("BraveSoftware").AppendASCII("Brave-Browser"),
            GetChromiumUserDataDir(root, *brave));
  EXPECT_TRUE(GetChromiumUserDataDir(base::FilePath(), *brave).empty());
}

TEST(ChromiumBrowserRegistryTest, SourceKey) {
  EXPECT_EQ("chrome/Profile 1",
            MakeChromiumImportSourceKey("chrome", "Profile 1"));
  EXPECT_EQ("opera/.", MakeChromiumImportSourceKey("opera", "."));
  EXPECT_EQ("", MakeChromiumImportSourceKey("", "Default"));
  EXPECT_EQ("", MakeChromiumImportSourceKey("chrome", ""));
}

TEST(ChromiumBrowserRegistryTest, ImportRootOverride) {
  const base::FilePath root(FILE_PATH_LITERAL("/fixture-root"));
  {
    ScopedChromiumImportRootOverride override_root(root);
    EXPECT_EQ(root, GetDefaultChromiumImportRoot());
  }
  EXPECT_NE(root, GetDefaultChromiumImportRoot());
}

}  // namespace
}  // namespace importer
