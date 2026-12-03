// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_profile_discovery.h"

#include <string>
#include <vector>

#include "base/check.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/common/importer/chromium_browser_registry.h"
#include "chrome/common/importer/chromium_import_test_util.h"
#include "components/user_data_importer/common/importer_data_types.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace importer {
namespace {

using test::ChromiumProfileFixture;
using test::FixtureProfileInfo;
using user_data_importer::SourceProfile;

class ChromiumProfileDiscoveryTest : public testing::Test {
 protected:
  void SetUp() override { ASSERT_TRUE(root_.CreateUniqueTempDir()); }

  base::FilePath UserDataDir(std::string_view browser_id) {
    const ChromiumBrowserInfo* browser = FindChromiumBrowser(browser_id);
    CHECK(browser);
    return GetChromiumUserDataDir(root_.GetPath(), *browser);
  }

  // Creates a profile directory with a Bookmarks file so it is importable.
  void MakeProfile(const base::FilePath& user_data_dir, std::string_view dir) {
    ChromiumProfileFixture profile(user_data_dir, dir);
    ASSERT_TRUE(profile.Create());
    ASSERT_TRUE(profile.WriteBookmarks({}, {}, {}));
  }

  std::vector<std::string> Dirs(const std::vector<SourceProfile>& profiles) {
    std::vector<std::string> dirs;
    for (const SourceProfile& profile : profiles) {
      dirs.push_back(profile.profile_dir);
    }
    return dirs;
  }

  base::ScopedTempDir root_;
};

TEST_F(ChromiumProfileDiscoveryTest, ReadsInfoCacheInOrderLastUsedFirst) {
  const base::FilePath dir = UserDataDir("chrome");
  MakeProfile(dir, "Default");
  MakeProfile(dir, "Profile 1");
  MakeProfile(dir, "Profile 2");
  ASSERT_TRUE(test::WriteLocalState(
      dir,
      {{.dir = "Default", .name = "Personal", .user_name = "a@example.com"},
       {.dir = "Profile 1", .name = "Work", .user_name = "b@example.com"},
       {.dir = "Profile 2", .name = "Side"}},
      "Profile 1", {"Default", "Profile 2", "Profile 1"}));

  std::vector<SourceProfile> profiles =
      DetectChromiumBrowserProfiles(*FindChromiumBrowser("chrome"), dir);
  ASSERT_EQ(3u, profiles.size());
  EXPECT_EQ((std::vector<std::string>{"Profile 1", "Default", "Profile 2"}),
            Dirs(profiles));

  const SourceProfile& work = profiles[0];
  EXPECT_EQ(user_data_importer::TYPE_CHROMIUM, work.importer_type);
  EXPECT_EQ("chrome", work.browser_id);
  EXPECT_EQ(u"Work", work.profile);
  EXPECT_EQ(u"b@example.com", work.account_label);
  EXPECT_EQ(u"Google Chrome", work.importer_name);
  EXPECT_EQ(dir.AppendASCII("Profile 1"), work.source_path);
  EXPECT_TRUE(work.last_used);
  EXPECT_FALSE(profiles[1].last_used);
  EXPECT_TRUE(work.services_supported & user_data_importer::FAVORITES);
}

TEST_F(ChromiumProfileDiscoveryTest, SkipsEphemeralSupervisedAndMissing) {
  const base::FilePath dir = UserDataDir("brave");
  MakeProfile(dir, "Default");
  MakeProfile(dir, "Profile 1");
  MakeProfile(dir, "Profile 2");
  ASSERT_TRUE(test::WriteLocalState(
      dir,
      {{.dir = "Default", .name = "Main"},
       {.dir = "Profile 1", .name = "Temp", .is_ephemeral = true},
       {.dir = "Profile 2", .name = "Kid", .is_supervised = true},
       {.dir = "Profile 3", .name = "Gone"},
       {.dir = "../escape", .name = "Bad"}},
      "Default", {}));

  std::vector<SourceProfile> profiles =
      DetectChromiumBrowserProfiles(*FindChromiumBrowser("brave"), dir);
  EXPECT_EQ(std::vector<std::string>{"Default"}, Dirs(profiles));
}

// The on-disk marker Chromium writes for a supervised profile, spelled out
// rather than through the fixture builder.
TEST_F(ChromiumProfileDiscoveryTest, ManagedUserIdMarksSupervised) {
  const base::FilePath dir = UserDataDir("chrome");
  MakeProfile(dir, "Default");
  MakeProfile(dir, "Profile 1");
  ASSERT_TRUE(test::WriteRawLocalState(dir,
                                       R"({"profile": {"info_cache": {
            "Default": {"name": "Parent", "managed_user_id": ""},
            "Profile 1": {"name": "Child", "managed_user_id": "abc123"}},
          "last_used": "Default"}})"));
  EXPECT_EQ(
      std::vector<std::string>{"Default"},
      Dirs(DetectChromiumBrowserProfiles(*FindChromiumBrowser("chrome"), dir)));
}

TEST_F(ChromiumProfileDiscoveryTest, MissingLocalStateFallsBackToDefault) {
  const base::FilePath dir = UserDataDir("edge");
  MakeProfile(dir, "Default");

  std::vector<SourceProfile> profiles =
      DetectChromiumBrowserProfiles(*FindChromiumBrowser("edge"), dir);
  ASSERT_EQ(1u, profiles.size());
  EXPECT_EQ("Default", profiles[0].profile_dir);
  EXPECT_EQ(u"Microsoft Edge", profiles[0].profile);
}

TEST_F(ChromiumProfileDiscoveryTest, MalformedLocalStateFallsBackToDefault) {
  const base::FilePath dir = UserDataDir("vivaldi");
  MakeProfile(dir, "Default");
  ASSERT_TRUE(test::WriteRawLocalState(dir, "{not json"));

  EXPECT_EQ(std::vector<std::string>{"Default"},
            Dirs(DetectChromiumBrowserProfiles(*FindChromiumBrowser("vivaldi"),
                                               dir)));
}

TEST_F(ChromiumProfileDiscoveryTest, EmptyProfileDirectoryIsSkipped) {
  const base::FilePath dir = UserDataDir("chromium");
  ASSERT_TRUE(base::CreateDirectory(dir.AppendASCII("Default")));
  EXPECT_TRUE(
      DetectChromiumBrowserProfiles(*FindChromiumBrowser("chromium"), dir)
          .empty());
}

TEST_F(ChromiumProfileDiscoveryTest, OperaFlatLayout) {
  const base::FilePath dir = UserDataDir("opera");
  MakeProfile(dir, kChromiumRootProfileDir);
  MakeProfile(dir.AppendASCII(kOperaSideProfilesDir), "work");

  std::vector<SourceProfile> profiles =
      DetectChromiumBrowserProfiles(*FindChromiumBrowser("opera"), dir);
  ASSERT_EQ(2u, profiles.size());
  EXPECT_EQ(".", profiles[0].profile_dir);
  EXPECT_EQ(dir, profiles[0].source_path);
  EXPECT_EQ("_side_profiles/work", profiles[1].profile_dir);
  EXPECT_EQ(dir.AppendASCII(kOperaSideProfilesDir).AppendASCII("work"),
            profiles[1].source_path);
}

TEST_F(ChromiumProfileDiscoveryTest, ServicesFollowFiles) {
  ChromiumProfileFixture profile(UserDataDir("chrome"), "Default");
  ASSERT_TRUE(profile.Create());
  EXPECT_EQ(user_data_importer::NONE,
            GetChromiumProfileServices(profile.path()));

  ASSERT_TRUE(profile.WriteHistory({}));
  ASSERT_TRUE(profile.WriteWebData({}, {}));
  ASSERT_TRUE(profile.WritePreferences("https://example.com/", false));
  uint16_t expected =
      user_data_importer::HISTORY | user_data_importer::SEARCH_ENGINES |
      user_data_importer::AUTOFILL_FORM_DATA | user_data_importer::HOME_PAGE;
  EXPECT_EQ(expected, GetChromiumProfileServices(profile.path()));

  const std::array<uint8_t, 16> key =
      test::DeriveSafeStorageKeyForTesting("fixture");
  ASSERT_TRUE(profile.WriteLogins({}, key));
#if BUILDFLAG(IS_MAC)
  expected |= user_data_importer::PASSWORDS;
#endif
  EXPECT_EQ(expected, GetChromiumProfileServices(profile.path()));
}

TEST_F(ChromiumProfileDiscoveryTest, DefaultBrowserFirstAndRunningFlag) {
  MakeProfile(UserDataDir("chrome"), "Default");
  MakeProfile(UserDataDir("arc"), "Default");
  MakeProfile(UserDataDir("dia"), "Default");

  std::vector<SourceProfile> profiles = DetectChromiumProfiles(
      root_.GetPath(), /*include_unconfirmed=*/false,
      "COMPANY.THEBROWSER.BROWSER",
      base::BindRepeating([](std::string_view bundle_id) {
        return bundle_id == "com.google.Chrome";
      }));
  ASSERT_EQ(2u, profiles.size());
  EXPECT_EQ("arc", profiles[0].browser_id);
  EXPECT_FALSE(profiles[0].source_running);
  EXPECT_EQ("chrome", profiles[1].browser_id);
  EXPECT_TRUE(profiles[1].source_running);

  // Dia only with the unconfirmed rows.
  profiles = DetectChromiumProfiles(root_.GetPath(), true, "",
                                    IsBundleRunningCallback());
  bool saw_dia = false;
  for (const SourceProfile& profile : profiles) {
    saw_dia |= profile.browser_id == "dia";
  }
  EXPECT_TRUE(saw_dia);
}

TEST_F(ChromiumProfileDiscoveryTest, EmptyRootFindsNothing) {
  EXPECT_TRUE(DetectChromiumProfiles(base::FilePath(), true, "",
                                     IsBundleRunningCallback())
                  .empty());
}

TEST_F(ChromiumProfileDiscoveryTest, FindByBundleId) {
  const ChromiumBrowserInfo* edge =
      FindChromiumBrowserByBundleId("com.microsoft.EDGEMAC");
  ASSERT_TRUE(edge);
  EXPECT_EQ("edge", edge->id);
  EXPECT_FALSE(FindChromiumBrowserByBundleId("com.apple.Safari"));
  EXPECT_FALSE(FindChromiumBrowserByBundleId(""));
}

TEST_F(ChromiumProfileDiscoveryTest, ReadsCustomHomePageOnly) {
  const base::FilePath dir = root_.GetPath().AppendASCII("profile");
  ASSERT_TRUE(base::CreateDirectory(dir));
  const base::FilePath prefs = dir.AppendASCII("Preferences");

  EXPECT_FALSE(ReadChromiumProfileHomePage(dir));  // No Preferences.

  ASSERT_TRUE(base::WriteFile(
      prefs,
      R"({"homepage":"https://home.example/","homepage_is_newtabpage":false})"));
  EXPECT_EQ(ReadChromiumProfileHomePage(dir), GURL("https://home.example/"));

  // The New Tab page (also Chromium's default when the flag is missing).
  ASSERT_TRUE(
      base::WriteFile(prefs, R"({"homepage":"https://home.example/"})"));
  EXPECT_FALSE(ReadChromiumProfileHomePage(dir));

  // Not http(s), and not JSON.
  ASSERT_TRUE(base::WriteFile(
      prefs, R"({"homepage":"file:///etc/","homepage_is_newtabpage":false})"));
  EXPECT_FALSE(ReadChromiumProfileHomePage(dir));
  ASSERT_TRUE(base::WriteFile(prefs, "{"));
  EXPECT_FALSE(ReadChromiumProfileHomePage(dir));
}

}  // namespace
}  // namespace importer
