// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/utility/importer/chromium_importer.h"

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "base/files/file_enumerator.h"
#include "base/files/scoped_temp_dir.h"
#include "base/memory/scoped_refptr.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "chrome/common/importer/chromium_import_test_util.h"
#include "chrome/common/importer/importer_bridge.h"
#include "chrome/common/importer/mock_importer_bridge.h"
#include "components/favicon_base/favicon_usage_data.h"
#include "components/strings/grit/components_strings.h"
#include "components/user_data_importer/common/imported_bookmark_entry.h"
#include "components/user_data_importer/common/importer_data_types.h"
#include "testing/gmock/include/gmock/gmock.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace {

using importer::test::ChromiumProfileFixture;
using importer::test::FixtureBookmark;
using testing::_;
using testing::Return;
using testing::SaveArg;
using user_data_importer::ImportedBookmarkEntry;

const base::Time kT0 = base::Time::FromSecondsSinceUnixEpoch(1'700'000'000);

bool IsEmptyDir(const base::FilePath& dir) {
  base::FileEnumerator enumerator(
      dir, false,
      base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES);
  return enumerator.Next().empty();
}

const ImportedBookmarkEntry* FindByTitle(
    const std::vector<ImportedBookmarkEntry>& entries,
    std::u16string_view title) {
  for (const ImportedBookmarkEntry& entry : entries) {
    if (entry.title == title) {
      return &entry;
    }
  }
  return nullptr;
}

class ChromiumImporterTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(source_root_.CreateUniqueTempDir());
    ASSERT_TRUE(temp_root_.CreateUniqueTempDir());
    profile_ = std::make_unique<ChromiumProfileFixture>(source_root_.GetPath(),
                                                        "Profile 1");
    ASSERT_TRUE(profile_->Create());

    // MockImporterBridge's destructor is private (it is ref-counted), so it
    // can't be wrapped in NiceMock; uninteresting calls only warn.
    bridge_ = base::MakeRefCounted<MockImporterBridge>();
    ON_CALL(*bridge_, GetLocalizedString(IDS_BOOKMARK_BAR_FOLDER_NAME))
        .WillByDefault(Return(u"Bookmarks bar"));
  }

  user_data_importer::SourceProfile MakeSource() {
    user_data_importer::SourceProfile source;
    source.importer_name = u"Google Chrome";
    source.importer_type = user_data_importer::TYPE_CHROMIUM;
    source.source_path = profile_->path();
    source.profile = u"Work";
    source.browser_id = "chrome";
    source.profile_dir = "Profile 1";
    return source;
  }

  void RunImport(uint16_t items) {
    auto importer = base::MakeRefCounted<ChromiumImporter>();
    importer->set_temp_root_for_testing(temp_root_.GetPath());
    importer->StartImport(MakeSource(), items, bridge_.get());
  }

  base::ScopedTempDir source_root_;
  base::ScopedTempDir temp_root_;
  std::unique_ptr<ChromiumProfileFixture> profile_;
  scoped_refptr<MockImporterBridge> bridge_;
};

TEST_F(ChromiumImporterTest, BookmarksFromAllRootsAndAccountFile) {
  ASSERT_TRUE(profile_->WriteBookmarks(
      /*bookmark_bar=*/
      {FixtureBookmark("News", "https://news.example/",
                       "A1B2C3D4-0000-4000-8000-000000000001", kT0),
       FixtureBookmark::Folder(
           "Work", "a1b2c3d4-0000-4000-8000-000000000002", kT0,
           {FixtureBookmark("Docs", "https://docs.example/",
                            "a1b2c3d4-0000-4000-8000-000000000003", kT0)}),
       FixtureBookmark::Folder("Empty", "a1b2c3d4-0000-4000-8000-000000000004",
                               kT0, {}),
       FixtureBookmark("Broken", "not a url", "", kT0)},
      /*other=*/
      {FixtureBookmark("Recipes", "https://food.example/", "not-a-guid", kT0)},
      /*synced=*/
      {FixtureBookmark("Phone", "https://phone.example/", "", kT0)}));
  ASSERT_TRUE(profile_->WriteBookmarks(
      {FixtureBookmark("Account", "https://account.example/", "", kT0)}, {}, {},
      /*account=*/true));

  std::vector<ImportedBookmarkEntry> bookmarks;
  std::u16string folder_name;
  EXPECT_CALL(*bridge_, AddBookmarks(_, _))
      .WillOnce(
          testing::DoAll(SaveArg<0>(&bookmarks), SaveArg<1>(&folder_name)));
  EXPECT_CALL(*bridge_, NotifyItemFailed(_, _)).Times(0);
  EXPECT_CALL(*bridge_, NotifyItemStarted(user_data_importer::FAVORITES));
  EXPECT_CALL(*bridge_, NotifyItemEnded(user_data_importer::FAVORITES));
  EXPECT_CALL(*bridge_, NotifyEnded());
  RunImport(user_data_importer::FAVORITES);

  EXPECT_EQ(u"Google Chrome \u00b7 Work", folder_name);
  ASSERT_EQ(6u, bookmarks.size());

  const ImportedBookmarkEntry* news = FindByTitle(bookmarks, u"News");
  ASSERT_TRUE(news);
  EXPECT_TRUE(news->in_toolbar);
  EXPECT_EQ(std::vector<std::u16string>{u"Bookmarks bar"}, news->path);
  EXPECT_EQ("a1b2c3d4-0000-4000-8000-000000000001", news->source_guid);
  EXPECT_EQ(kT0, news->creation_time);

  const ImportedBookmarkEntry* docs = FindByTitle(bookmarks, u"Docs");
  ASSERT_TRUE(docs);
  EXPECT_EQ((std::vector<std::u16string>{u"Bookmarks bar", u"Work"}),
            docs->path);

  const ImportedBookmarkEntry* empty = FindByTitle(bookmarks, u"Empty");
  ASSERT_TRUE(empty);
  EXPECT_TRUE(empty->is_folder);

  const ImportedBookmarkEntry* recipes = FindByTitle(bookmarks, u"Recipes");
  ASSERT_TRUE(recipes);
  EXPECT_FALSE(recipes->in_toolbar);
  EXPECT_TRUE(recipes->path.empty());
  EXPECT_TRUE(recipes->source_guid.empty());

  const ImportedBookmarkEntry* phone = FindByTitle(bookmarks, u"Phone");
  ASSERT_TRUE(phone);
  EXPECT_EQ(std::vector<std::u16string>{u"Mobile bookmarks"}, phone->path);

  EXPECT_TRUE(FindByTitle(bookmarks, u"Account"));
  EXPECT_FALSE(FindByTitle(bookmarks, u"Broken"));

  EXPECT_TRUE(IsEmptyDir(temp_root_.GetPath()));
}

TEST_F(ChromiumImporterTest, MalformedBookmarksFailsOnlyThatFile) {
  ASSERT_TRUE(profile_->WriteRawBookmarks("{\"roots\": [unterminated"));
  ASSERT_TRUE(profile_->WriteBookmarks(
      {FixtureBookmark("Account", "https://account.example/", "", kT0)}, {}, {},
      /*account=*/true));

  std::vector<ImportedBookmarkEntry> bookmarks;
  EXPECT_CALL(*bridge_,
              NotifyItemFailed(user_data_importer::FAVORITES,
                               importer::ImportItemError::kSourceMalformed));
  EXPECT_CALL(*bridge_, AddBookmarks(_, _)).WillOnce(SaveArg<0>(&bookmarks));
  EXPECT_CALL(*bridge_, NotifyItemEnded(user_data_importer::FAVORITES));
  RunImport(user_data_importer::FAVORITES);

  ASSERT_EQ(1u, bookmarks.size());
  EXPECT_EQ(u"Account", bookmarks[0].title);
}

TEST_F(ChromiumImporterTest, NoBookmarksFileIsNotAFailure) {
  EXPECT_CALL(*bridge_, NotifyItemFailed(_, _)).Times(0);
  EXPECT_CALL(*bridge_, AddBookmarks(_, _)).Times(0);
  EXPECT_CALL(*bridge_, NotifyItemStarted(user_data_importer::FAVORITES));
  EXPECT_CALL(*bridge_, NotifyItemEnded(user_data_importer::FAVORITES));
  RunImport(user_data_importer::FAVORITES);
}

TEST_F(ChromiumImporterTest, FaviconsForBookmarkedPages) {
  ASSERT_TRUE(profile_->WriteBookmarks(
      {FixtureBookmark("A", "https://a.example/", "", kT0),
       FixtureBookmark("B", "https://b.example/", "", kT0)},
      {}, {}));
  importer::test::FixtureFavicon icon;
  icon.page_url = "https://a.example/";
  icon.icon_url = "https://a.example/favicon.ico";
  icon.png_data = importer::test::TinyPngForTesting();
  importer::test::FixtureFavicon unrelated = icon;
  unrelated.page_url = "https://not-bookmarked.example/";
  unrelated.icon_url = "https://not-bookmarked.example/favicon.ico";
  ASSERT_TRUE(profile_->WriteFavicons({icon, unrelated}));

  favicon_base::FaviconUsageDataList favicons;
  EXPECT_CALL(*bridge_, SetFavicons(_)).WillOnce(SaveArg<0>(&favicons));
  RunImport(user_data_importer::FAVORITES);

  ASSERT_EQ(1u, favicons.size());
  EXPECT_EQ(GURL("https://a.example/favicon.ico"), favicons[0].favicon_url);
  EXPECT_EQ(std::set<GURL>{GURL("https://a.example/")}, favicons[0].urls);
  EXPECT_FALSE(favicons[0].png_data.empty());
}

TEST_F(ChromiumImporterTest, ProfileNamedLikeBrowserUsesBrowserName) {
  ASSERT_TRUE(profile_->WriteBookmarks(
      {FixtureBookmark("A", "https://a.example/", "", kT0)}, {}, {}));
  std::u16string folder_name;
  EXPECT_CALL(*bridge_, AddBookmarks(_, _)).WillOnce(SaveArg<1>(&folder_name));

  auto importer = base::MakeRefCounted<ChromiumImporter>();
  importer->set_temp_root_for_testing(temp_root_.GetPath());
  user_data_importer::SourceProfile source = MakeSource();
  source.profile = source.importer_name;
  importer->StartImport(source, user_data_importer::FAVORITES, bridge_.get());

  EXPECT_EQ(u"Google Chrome", folder_name);
}

}  // namespace
