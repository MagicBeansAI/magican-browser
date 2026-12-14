// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/utility/importer/chromium_importer.h"

#include <array>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/memory/scoped_refptr.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "chrome/common/importer/chromium_import_test_util.h"
#include "chrome/common/importer/imported_encrypted_login.h"
#include "chrome/common/importer/importer_autofill_form_data_entry.h"
#include "chrome/common/importer/importer_bridge.h"
#include "chrome/common/importer/mock_importer_bridge.h"
#include "chrome/common/importer/profile_import.mojom.h"
#include "components/favicon_base/favicon_usage_data.h"
#include "components/strings/grit/components_strings.h"
#include "components/user_data_importer/common/imported_bookmark_entry.h"
#include "components/user_data_importer/common/importer_data_types.h"
#include "components/user_data_importer/common/importer_url_row.h"
#include "testing/gmock/include/gmock/gmock.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace {

using importer::test::ChromiumProfileFixture;
using importer::test::FixtureBookmark;
using testing::_;
using testing::Return;
using testing::SaveArg;
using user_data_importer::ImportedBookmarkEntry;

constexpr base::Time kT0 = base::Time::FromSecondsSinceUnixEpoch(1'700'000'000);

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
    source.snapshot_dir = temp_root_.GetPath();
    return source;
  }

  void RunImport(uint16_t items) {
    auto importer = base::MakeRefCounted<ChromiumImporter>();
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
  user_data_importer::SourceProfile source = MakeSource();
  source.profile = source.importer_name;
  importer->StartImport(source, user_data_importer::FAVORITES, bridge_.get());

  EXPECT_EQ(u"Google Chrome", folder_name);
}

TEST_F(ChromiumImporterTest, HistoryHttpOnlyVisibleWithWebKitTimes) {
  const base::Time t1 = kT0 + base::Hours(1);
  ASSERT_TRUE(profile_->WriteHistory({
      {.url = "https://a.example/",
       .title = "A",
       .visit_count = 7,
       .typed_count = 3,
       .last_visit = t1},
      {.url = "http://b.example/", .title = "B", .last_visit = kT0},
      {.url = "chrome://settings/", .title = "Settings", .last_visit = kT0},
      {.url = "file:///etc/hosts", .title = "File", .last_visit = kT0},
      {.url = "https://frame.example/",
       .title = "Frame",
       .last_visit = kT0,
       .hidden = true},
  }));

  std::vector<user_data_importer::ImporterURLRow> rows;
  EXPECT_CALL(*bridge_, SetHistoryItems(_, _)).WillOnce(SaveArg<0>(&rows));
  EXPECT_CALL(*bridge_, NotifyItemFailed(_, _)).Times(0);
  RunImport(user_data_importer::HISTORY);

  ASSERT_EQ(2u, rows.size());
  // Newest first.
  EXPECT_EQ(GURL("https://a.example/"), rows[0].url);
  EXPECT_EQ(u"A", rows[0].title);
  EXPECT_EQ(7, rows[0].visit_count);
  EXPECT_EQ(3, rows[0].typed_count);
  EXPECT_EQ(t1, rows[0].last_visit);
  EXPECT_FALSE(rows[0].hidden);
  EXPECT_EQ(GURL("http://b.example/"), rows[1].url);
}

TEST_F(ChromiumImporterTest, CorruptHistoryCopyFailsItem) {
  ASSERT_TRUE(profile_->WriteRawFile("History", std::string(8192, 'x')));
  EXPECT_CALL(*bridge_, SetHistoryItems(_, _)).Times(0);
  EXPECT_CALL(*bridge_,
              NotifyItemFailed(user_data_importer::HISTORY,
                               importer::ImportItemError::kSourceUnreadable));
  EXPECT_CALL(*bridge_, NotifyItemEnded(user_data_importer::HISTORY));
  RunImport(user_data_importer::HISTORY);
  EXPECT_TRUE(IsEmptyDir(temp_root_.GetPath()));
}

TEST_F(ChromiumImporterTest, OnlyUserSearchEngines) {
  ASSERT_TRUE(profile_->WriteWebData(
      {{.short_name = "Google",
        .keyword = "google.com",
        .url = "{google:baseURL}search?q={searchTerms}",
        .prepopulate_id = 1},
       {.short_name = "Wiki",
        .keyword = "w",
        .url = "https://en.wikipedia.org/w/index.php?search={searchTerms}"},
       {.short_name = "Bookmarks",
        .keyword = "@bookmarks",
        .url = "chrome://bookmarks/?q={searchTerms}",
        .starter_pack_id = 1},
       {.short_name = "Corp",
        .keyword = "corp",
        .url = "https://corp.example/?q={searchTerms}",
        .created_by_policy = true},
       // Discovered by Chromium on a site the user visited.
       {.short_name = "shop.example",
        .keyword = "shop.example",
        .url = "https://shop.example/search?q={searchTerms}",
        .safe_for_autoreplace = true,
        .is_active = 0},
       // Added by the user, then turned off.
       {.short_name = "Off",
        .keyword = "off",
        .url = "https://off.example/?q={searchTerms}",
        .is_active = 2}},
      {}));

  std::vector<user_data_importer::SearchEngineInfo> engines;
  bool unique_on_host_and_path = false;
  EXPECT_CALL(*bridge_, SetKeywords(_, _))
      .WillOnce(testing::DoAll(SaveArg<0>(&engines),
                               SaveArg<1>(&unique_on_host_and_path)));
  RunImport(user_data_importer::SEARCH_ENGINES);

  ASSERT_EQ(1u, engines.size());
  EXPECT_EQ(u"Wiki", engines[0].display_name);
  EXPECT_EQ(u"w", engines[0].keyword);
  EXPECT_EQ(u"https://en.wikipedia.org/w/index.php?search={searchTerms}",
            engines[0].url);
  EXPECT_TRUE(unique_on_host_and_path);
}

TEST_F(ChromiumImporterTest, AutofillEntriesAndSharedWebDataCopy) {
  const base::Time created = base::Time::FromTimeT(1'600'000'000);
  const base::Time used = base::Time::FromTimeT(1'700'000'000);
  ASSERT_TRUE(profile_->WriteWebData(
      {{.short_name = "Wiki",
        .keyword = "w",
        .url = "https://en.wikipedia.org/w/index.php?search={searchTerms}"}},
      {{.name = "email",
        .value = "a@example.com",
        .date_created = created,
        .date_last_used = used,
        .count = 4}}));

  std::vector<ImporterAutofillFormDataEntry> entries;
  EXPECT_CALL(*bridge_, SetKeywords(_, _));
  EXPECT_CALL(*bridge_, SetAutofillFormData(_)).WillOnce(SaveArg<0>(&entries));
  RunImport(user_data_importer::SEARCH_ENGINES |
            user_data_importer::AUTOFILL_FORM_DATA);

  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ(u"email", entries[0].name);
  EXPECT_EQ(u"a@example.com", entries[0].value);
  EXPECT_EQ(4, entries[0].times_used);
  EXPECT_EQ(created, entries[0].first_used);
  EXPECT_EQ(used, entries[0].last_used);
}

TEST_F(ChromiumImporterTest, HomePage) {
  ASSERT_TRUE(profile_->WritePreferences("https://home.example/", false));
  EXPECT_CALL(*bridge_, AddHomePage(GURL("https://home.example/")));
  RunImport(user_data_importer::HOME_PAGE);
}

TEST_F(ChromiumImporterTest, NewTabHomePageIsNotImported) {
  ASSERT_TRUE(profile_->WritePreferences("https://home.example/", true));
  EXPECT_CALL(*bridge_, AddHomePage(_)).Times(0);
  RunImport(user_data_importer::HOME_PAGE);
}

TEST_F(ChromiumImporterTest, EveryRequestedItemStartsAndEnds) {
  const uint16_t items =
      user_data_importer::HISTORY | user_data_importer::FAVORITES |
      user_data_importer::SEARCH_ENGINES | user_data_importer::HOME_PAGE |
      user_data_importer::AUTOFILL_FORM_DATA;
  for (user_data_importer::ImportItem item :
       {user_data_importer::HISTORY, user_data_importer::FAVORITES,
        user_data_importer::SEARCH_ENGINES, user_data_importer::HOME_PAGE,
        user_data_importer::AUTOFILL_FORM_DATA}) {
    EXPECT_CALL(*bridge_, NotifyItemStarted(item));
    EXPECT_CALL(*bridge_, NotifyItemEnded(item));
  }
  EXPECT_CALL(*bridge_, NotifyStarted());
  EXPECT_CALL(*bridge_, NotifyEnded());
  // An empty profile: nothing to import, nothing failed.
  EXPECT_CALL(*bridge_, NotifyItemFailed(_, _)).Times(0);
  RunImport(items);
}

TEST_F(ChromiumImporterTest, HistoryWatermarkReadsOnlyNewerVisits) {
  ASSERT_TRUE(profile_->WriteHistory({
      {.url = "https://old.example/", .last_visit = kT0},
      {.url = "https://new.example/", .last_visit = kT0 + base::Hours(2)},
  }));
  std::vector<user_data_importer::ImporterURLRow> rows;
  EXPECT_CALL(*bridge_, SetHistoryItems(_, _)).WillOnce(SaveArg<0>(&rows));

  auto importer = base::MakeRefCounted<ChromiumImporter>();
  user_data_importer::SourceProfile source = MakeSource();
  source.history_watermark = kT0;
  importer->StartImport(source, user_data_importer::HISTORY, bridge_.get());

  ASSERT_EQ(1u, rows.size());
  EXPECT_EQ(GURL("https://new.example/"), rows[0].url);
}

TEST_F(ChromiumImporterTest, WorkspaceCopyPreservesEarlierVisitsForOneUrl) {
  const base::Time recent = kT0 + base::Hours(1);
  ASSERT_TRUE(profile_->WriteHistory(
      {{.url = "https://a.example/", .last_visit = recent}}));
  ASSERT_TRUE(profile_->WriteHistoryVisits({kT0, recent}));

  std::vector<user_data_importer::ImporterURLRow> rows;
  EXPECT_CALL(*bridge_, SetHistoryItems(_, _)).WillOnce(SaveArg<0>(&rows));
  EXPECT_CALL(*bridge_, NotifyItemFailed(_, _)).Times(0);
  auto source = MakeSource();
  source.require_complete_copy = true;
  auto importer = base::MakeRefCounted<ChromiumImporter>();
  importer->StartImport(source, user_data_importer::HISTORY, bridge_.get());

  ASSERT_EQ(2u, rows.size());
  EXPECT_EQ(recent, rows[0].last_visit);
  EXPECT_EQ(kT0, rows[1].last_visit);
  EXPECT_EQ(rows[0].url, rows[1].url);
}

TEST_F(ChromiumImporterTest, WorkspaceCopyRefusesHistoryWithoutVisits) {
  ASSERT_TRUE(profile_->WriteHistory(
      {{.url = "https://a.example/", .last_visit = kT0}}));
  EXPECT_CALL(*bridge_, SetHistoryItems(_, _)).Times(0);
  EXPECT_CALL(*bridge_,
              NotifyItemFailed(user_data_importer::HISTORY,
                               importer::ImportItemError::kSourceMalformed));
  auto source = MakeSource();
  source.require_complete_copy = true;
  auto importer = base::MakeRefCounted<ChromiumImporter>();
  importer->StartImport(source, user_data_importer::HISTORY, bridge_.get());
}

TEST_F(ChromiumImporterTest, WorkspaceCopyRefusesAnIncompleteBookmarkTree) {
  ASSERT_TRUE(profile_->WriteBookmarks(
      {FixtureBookmark("Good", "https://a.example/", "", kT0),
       FixtureBookmark("Unreadable URL", "not a URL", "", kT0)},
      {}, {}));
  std::string verified_bytes;
  ASSERT_TRUE(base::ReadFileToString(profile_->path().AppendASCII("Bookmarks"),
                                     &verified_bytes));
  auto verified = chrome::mojom::VerifiedWorkspaceBookmarks::New();
  verified->local = mojo_base::BigBuffer(base::as_byte_span(verified_bytes));
  EXPECT_CALL(*bridge_, AddBookmarks(_, _)).Times(0);
  EXPECT_CALL(*bridge_,
              NotifyItemFailed(user_data_importer::FAVORITES,
                               importer::ImportItemError::kSourceMalformed));
  auto source = MakeSource();
  source.require_complete_copy = true;
  auto importer = base::MakeRefCounted<ChromiumImporter>();
  importer->SetVerifiedWorkspaceBookmarks(std::move(verified));
  importer->StartImport(source, user_data_importer::FAVORITES, bridge_.get());
}

TEST_F(ChromiumImporterTest, WorkspaceCopyConsumesVerifiedBytesWithoutMirror) {
  const std::string account = R"({"roots":{"other":{"children":[
      {"type":"url","name":"From encrypted","url":"https://a.example/"}]}}})";
  auto verified = chrome::mojom::VerifiedWorkspaceBookmarks::New();
  verified->account = mojo_base::BigBuffer(base::as_byte_span(account));

  std::vector<ImportedBookmarkEntry> bookmarks;
  EXPECT_CALL(*bridge_, AddBookmarks(_, _)).WillOnce(SaveArg<0>(&bookmarks));
  EXPECT_CALL(*bridge_, NotifyItemFailed(_, _)).Times(0);
  auto source = MakeSource();
  source.require_complete_copy = true;
  auto importer = base::MakeRefCounted<ChromiumImporter>();
  importer->SetVerifiedWorkspaceBookmarks(std::move(verified));
  importer->StartImport(source, user_data_importer::FAVORITES, bridge_.get());

  ASSERT_EQ(1u, bookmarks.size());
  EXPECT_EQ(GURL("https://a.example/"), bookmarks[0].url);
}

TEST_F(ChromiumImporterTest, HistoryUsesBrowserImportedSource) {
  ASSERT_TRUE(profile_->WriteHistory(
      {{.url = "https://a.example/", .last_visit = kT0}}));
  EXPECT_CALL(
      *bridge_,
      SetHistoryItems(_, user_data_importer::VISIT_SOURCE_BROWSER_IMPORTED));
  RunImport(user_data_importer::HISTORY);
}

TEST_F(ChromiumImporterTest, BookmarksWatermarkSkipsOlderEntries) {
  ASSERT_TRUE(profile_->WriteBookmarks(
      {FixtureBookmark("Old", "https://old.example/", "", kT0),
       FixtureBookmark("New", "https://new.example/", "",
                       kT0 + base::Minutes(5))},
      {}, {}));
  std::vector<ImportedBookmarkEntry> bookmarks;
  EXPECT_CALL(*bridge_, AddBookmarks(_, _)).WillOnce(SaveArg<0>(&bookmarks));

  auto importer = base::MakeRefCounted<ChromiumImporter>();
  user_data_importer::SourceProfile source = MakeSource();
  source.bookmarks_watermark = kT0;
  importer->StartImport(source, user_data_importer::FAVORITES, bridge_.get());

  ASSERT_EQ(1u, bookmarks.size());
  EXPECT_EQ(u"New", bookmarks[0].title);
}

TEST_F(ChromiumImporterTest, NothingNewSendsNoBookmarks) {
  ASSERT_TRUE(profile_->WriteBookmarks(
      {FixtureBookmark("Old", "https://old.example/", "", kT0)}, {}, {}));
  EXPECT_CALL(*bridge_, AddBookmarks(_, _)).Times(0);

  auto importer = base::MakeRefCounted<ChromiumImporter>();
  user_data_importer::SourceProfile source = MakeSource();
  source.bookmarks_watermark = kT0;
  importer->StartImport(source, user_data_importer::FAVORITES, bridge_.get());
}

TEST_F(ChromiumImporterTest, PasswordsStayEncrypted) {
  const std::array<uint8_t, 16> key =
      importer::test::DeriveSafeStorageKeyForTesting("fixture keychain");
  importer::test::FixtureLogin login;
  login.origin_url = "https://a.example/";
  login.signon_realm = "https://a.example/";
  login.username = "alice";
  login.password = "pw-a";
  importer::test::FixtureLogin blocked;
  blocked.origin_url = "https://never.example/";
  blocked.signon_realm = "https://never.example/";
  blocked.blocked_by_user = true;
  blocked.raw_password_value = std::vector<uint8_t>();
  ASSERT_TRUE(profile_->WriteLogins({login, blocked}, key));
  importer::test::FixtureLogin account_login = login;
  account_login.origin_url = "https://b.example/";
  account_login.signon_realm = "https://b.example/";
  account_login.scheme = importer::test::FixtureLoginScheme::kBasic;
  ASSERT_TRUE(profile_->WriteLogins({account_login}, key, /*account=*/true));

  std::vector<ImportedEncryptedLogin> logins;
  EXPECT_CALL(*bridge_, SetEncryptedLogins(_)).WillOnce(SaveArg<0>(&logins));
  EXPECT_CALL(*bridge_, SetPasswordForm(_)).Times(0);
  EXPECT_CALL(*bridge_, NotifyItemFailed(_, _)).Times(0);
  RunImport(user_data_importer::PASSWORDS);

  ASSERT_EQ(3u, logins.size());
  EXPECT_EQ("https://a.example/", logins[0].origin_url);
  EXPECT_EQ(u"alice", logins[0].username);
  EXPECT_FALSE(logins[0].blocked_by_user);
  EXPECT_EQ(0, logins[0].scheme);
  // Sent exactly as stored: the import process has no key.
  EXPECT_EQ(importer::test::EncryptV10ForTesting(key, "pw-a").size(),
            logins[0].encrypted_password.size());
  const std::string blob(logins[0].encrypted_password.begin(),
                         logins[0].encrypted_password.end());
  EXPECT_EQ(0u, blob.find("v10"));
  EXPECT_EQ(std::string::npos, blob.find("pw-a"));
  EXPECT_TRUE(logins[1].blocked_by_user);
  EXPECT_EQ("https://b.example/", logins[2].origin_url);
  EXPECT_EQ(1, logins[2].scheme);
  EXPECT_TRUE(IsEmptyDir(temp_root_.GetPath()));
}

TEST_F(ChromiumImporterTest, PasswordsNotRequestedAreNotRead) {
  const std::array<uint8_t, 16> key =
      importer::test::DeriveSafeStorageKeyForTesting("fixture keychain");
  importer::test::FixtureLogin login;
  login.origin_url = "https://a.example/";
  login.signon_realm = "https://a.example/";
  login.password = "pw-a";
  ASSERT_TRUE(profile_->WriteLogins({login}, key));
  EXPECT_CALL(*bridge_, SetEncryptedLogins(_)).Times(0);
  // Other items may start; PASSWORDS must not (later expectations win).
  EXPECT_CALL(*bridge_, NotifyItemStarted(_)).Times(testing::AnyNumber());
  EXPECT_CALL(*bridge_, NotifyItemStarted(user_data_importer::PASSWORDS))
      .Times(0);
  RunImport(user_data_importer::HISTORY | user_data_importer::FAVORITES);
}

TEST_F(ChromiumImporterTest, CorruptLoginDatabaseFailsPasswordsOnly) {
  ASSERT_TRUE(profile_->WriteRawFile("Login Data", std::string(8192, 'x')));
  EXPECT_CALL(*bridge_, SetEncryptedLogins(_)).Times(0);
  EXPECT_CALL(*bridge_,
              NotifyItemFailed(user_data_importer::PASSWORDS,
                               importer::ImportItemError::kSourceUnreadable));
  EXPECT_CALL(*bridge_, NotifyItemEnded(user_data_importer::PASSWORDS));
  RunImport(user_data_importer::PASSWORDS);
}

TEST_F(ChromiumImporterTest, FaviconsBackfilledForAlreadyImportedBookmarks) {
  // The bookmark came in on an earlier import (before the watermark), when
  // the Favicons file was busy. Now the icon is readable.
  ASSERT_TRUE(profile_->WriteBookmarks(
      {FixtureBookmark("Old", "https://old.example/", "", kT0)}, {}, {}));
  importer::test::FixtureFavicon icon;
  icon.page_url = "https://old.example/";
  icon.icon_url = "https://old.example/favicon.ico";
  icon.png_data = importer::test::TinyPngForTesting();
  ASSERT_TRUE(profile_->WriteFavicons({icon}));

  favicon_base::FaviconUsageDataList favicons;
  EXPECT_CALL(*bridge_, AddBookmarks(_, _)).Times(0);
  EXPECT_CALL(*bridge_, SetFavicons(_)).WillOnce(SaveArg<0>(&favicons));

  auto importer = base::MakeRefCounted<ChromiumImporter>();
  user_data_importer::SourceProfile source = MakeSource();
  source.bookmarks_watermark = kT0;
  importer->StartImport(source, user_data_importer::FAVORITES, bridge_.get());

  ASSERT_EQ(1u, favicons.size());
  EXPECT_EQ(std::set<GURL>{GURL("https://old.example/")}, favicons[0].urls);
}

}  // namespace
