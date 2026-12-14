// Copyright 2013 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/profile_writer.h"

#include <stddef.h>

#include <string>

#include "base/functional/bind.h"
#include "base/run_loop.h"
#include "base/strings/utf_string_conversions.h"
#include "base/test/bind.h"
#include "base/test/test_future.h"
#include "base/time/time.h"
#include "chrome/browser/bookmarks/bookmark_model_factory.h"
#include "chrome/browser/history/history_service_factory.h"
#include "chrome/browser/password_manager/password_manager_test_util.h"
#include "chrome/browser/search_engines/template_url_service_factory.h"
#include "chrome/common/pref_names.h"
#include "chrome/test/base/testing_profile.h"
#include "components/bookmarks/browser/bookmark_model.h"
#include "components/bookmarks/browser/bookmark_node.h"
#include "components/bookmarks/browser/bookmark_utils.h"
#include "components/bookmarks/browser/titled_url_match.h"
#include "components/bookmarks/browser/url_and_title.h"
#include "components/bookmarks/common/bookmark_metrics.h"
#include "components/bookmarks/test/bookmark_test_helpers.h"
#include "components/history/core/browser/history_service.h"
#include "components/history/core/browser/history_types.h"
#include "components/password_manager/core/browser/password_manager_test_utils.h"
#include "components/password_manager/core/browser/password_store/test_password_store.h"
#include "components/password_manager/core/browser/password_string.h"
#include "components/password_manager/core/common/password_manager_pref_names.h"
#include "components/prefs/pref_service.h"
#include "components/query_parser/query_parser.h"
#include "components/signin/public/base/signin_switches.h"
#include "components/sync_preferences/testing_pref_service_syncable.h"
#include "components/user_data_importer/common/imported_bookmark_entry.h"
#include "content/public/test/browser_task_environment.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace {
using bookmarks::BookmarkModel;
using bookmarks::TitledUrlMatch;
using bookmarks::UrlAndTitle;
using password_manager::PasswordForm;
using password_manager::PasswordString;
using password_manager::TestPasswordStore;

PasswordForm MakePasswordForm() {
  PasswordForm form;
  form.url = GURL("https://example.com/");
  form.signon_realm = form.url.DeprecatedGetOriginAsURL().spec();
  form.username_value = u"user@gmail.com";
  form.password_value = PasswordString(u"s3cre3t");
  form.in_store = PasswordForm::Store::kProfileStore;
  return form;
}

}  // namespace

class TestProfileWriter : public ProfileWriter {
 public:
  explicit TestProfileWriter(Profile* profile) : ProfileWriter(profile) {}
 protected:
  ~TestProfileWriter() override = default;
};

class ProfileWriterTest : public testing::Test {
 public:
  ProfileWriterTest() = default;

  ProfileWriterTest(const ProfileWriterTest&) = delete;
  ProfileWriterTest& operator=(const ProfileWriterTest&) = delete;

  ~ProfileWriterTest() override = default;

  void SetUp() override {
    TestingProfile::Builder profile_builder;
    profile_builder.AddTestingFactory(
        BookmarkModelFactory::GetInstance(),
        BookmarkModelFactory::GetDefaultFactory());
    profile_builder.AddTestingFactory(
        HistoryServiceFactory::GetInstance(),
        HistoryServiceFactory::GetDefaultFactory());
    profile_ = profile_builder.Build();

    TestingProfile::Builder second_profile_builder;
    second_profile_builder.AddTestingFactory(
        BookmarkModelFactory::GetInstance(),
        BookmarkModelFactory::GetDefaultFactory());
    second_profile_builder.AddTestingFactory(
        HistoryServiceFactory::GetInstance(),
        HistoryServiceFactory::GetDefaultFactory());
    second_profile_ = second_profile_builder.Build();
  }

  TestingProfile* profile() { return profile_.get(); }

  TestingProfile* second_profile() { return second_profile_.get(); }

  // Create test bookmark entries to be added to ProfileWriter to
  // simulate bookmark importing.
  void CreateImportedBookmarksEntries() {
    AddImportedBookmarkEntry(GURL("http://www.google.com"), u"Google");
    AddImportedBookmarkEntry(GURL("http://www.yahoo.com"), u"Yahoo");
  }

  // Helper function to create history entries.
  history::URLRow MakeURLRow(const char* url,
                             std::u16string title,
                             int visit_count,
                             int days_since_last_visit,
                             int typed_count) {
    history::URLRow row(GURL(url), 0);
    row.set_title(title);
    row.set_visit_count(visit_count);
    row.set_typed_count(typed_count);
    row.set_last_visit(base::Time::NowFromSystemTime() -
                       base::Days(days_since_last_visit));
    return row;
  }

  // Create test history entries to be added to ProfileWriter to
  // simulate history importing.
  void CreateHistoryPageEntries() {
    history::URLRow row1(
        MakeURLRow("http://www.google.com", u"Google", 3, 10, 1));
    history::URLRow row2(
        MakeURLRow("http://www.yahoo.com", u"Yahoo", 3, 30, 10));
    pages_.push_back(row1);
    pages_.push_back(row2);
  }

  void VerifyBookmarksCount(const std::vector<UrlAndTitle>& bookmarks_record,
                            BookmarkModel* bookmark_model,
                            size_t expected) {
    for (auto bookmark : bookmarks_record) {
      std::vector<TitledUrlMatch> matches =
          bookmark_model->GetBookmarksMatching(
              bookmark.title, 10, query_parser::MatchingAlgorithm::DEFAULT);
      EXPECT_EQ(expected, matches.size());
    }
  }

  void VerifyHistoryCount(Profile* profile) {
    history::HistoryService* history_service =
        HistoryServiceFactory::GetForProfile(
            profile, ServiceAccessType::EXPLICIT_ACCESS);
    history::QueryOptions options;
    base::CancelableTaskTracker history_task_tracker;
    base::test::TestFuture<history::QueryResults> query_results_future;
    history_service->QueryHistory(std::u16string(), options,
                                  query_results_future.GetCallback(),
                                  &history_task_tracker);
    history_count_ = query_results_future.Get().size();
  }

  // Creates a TemplateURL from the provided data.
  std::unique_ptr<TemplateURL> CreateTemplateURL(const std::string& keyword,
                                                 const std::string& url,
                                                 const std::string& short_name);

 protected:
  std::vector<user_data_importer::ImportedBookmarkEntry> bookmarks_;
  history::URLRows pages_;
  size_t history_count_;

 private:
  void AddImportedBookmarkEntry(const GURL& url, const std::u16string& title) {
    base::Time date;
    user_data_importer::ImportedBookmarkEntry entry;
    entry.creation_time = date;
    entry.url = url;
    entry.title = title;
    entry.in_toolbar = true;
    entry.is_folder = false;
    bookmarks_.push_back(entry);
  }

  content::BrowserTaskEnvironment task_environment_;
  base::test::ScopedFeatureList scoped_feature_list_{
      switches::kSyncEnableBookmarksInTransportMode};
  std::unique_ptr<TestingProfile> profile_;
  std::unique_ptr<TestingProfile> second_profile_;
};

// Add bookmarks via ProfileWriter to profile1 when profile2 also exists.
TEST_F(ProfileWriterTest, CheckBookmarksWithMultiProfile) {
  BookmarkModel* bookmark_model2 =
      BookmarkModelFactory::GetForBrowserContext(second_profile());
  bookmarks::test::WaitForBookmarkModelToLoad(bookmark_model2);
  bookmarks::AddIfNotBookmarked(bookmark_model2, GURL("http://www.bing.com"),
                                u"Bing");

  CreateImportedBookmarksEntries();
  BookmarkModel* bookmark_model1 =
      BookmarkModelFactory::GetForBrowserContext(profile());
  bookmarks::test::WaitForBookmarkModelToLoad(bookmark_model1);

  scoped_refptr<TestProfileWriter> profile_writer(
      new TestProfileWriter(profile()));
  profile_writer->AddBookmarks(bookmarks_, u"Imported from Firefox");

  std::vector<UrlAndTitle> url_record1 = bookmark_model1->GetUniqueUrls();
  EXPECT_EQ(2u, url_record1.size());

  std::vector<UrlAndTitle> url_record2 = bookmark_model2->GetUniqueUrls();
  EXPECT_EQ(1u, url_record2.size());
}

// Verify that bookmarks are duplicated when added twice.
TEST_F(ProfileWriterTest, CheckBookmarksAfterWritingDataTwice) {
  CreateImportedBookmarksEntries();
  BookmarkModel* bookmark_model =
      BookmarkModelFactory::GetForBrowserContext(profile());
  bookmarks::test::WaitForBookmarkModelToLoad(bookmark_model);

  scoped_refptr<TestProfileWriter> profile_writer(
      new TestProfileWriter(profile()));
  profile_writer->AddBookmarks(bookmarks_, u"Imported from Firefox");
  std::vector<UrlAndTitle> bookmarks_record = bookmark_model->GetUniqueUrls();
  EXPECT_EQ(2u, bookmarks_record.size());

  VerifyBookmarksCount(bookmarks_record, bookmark_model, 1);

  profile_writer->AddBookmarks(bookmarks_, u"Imported from Firefox");
  // Verify that duplicate bookmarks exist.
  VerifyBookmarksCount(bookmarks_record, bookmark_model, 2);
}

TEST_F(ProfileWriterTest, CheckBookmarksWrittenToAccountStorageIfPresent) {
  CreateImportedBookmarksEntries();
  BookmarkModel* bookmark_model =
      BookmarkModelFactory::GetForBrowserContext(profile());
  bookmarks::test::WaitForBookmarkModelToLoad(bookmark_model);
  bookmark_model->CreateAccountPermanentFolders();

  scoped_refptr<TestProfileWriter> profile_writer(
      new TestProfileWriter(profile()));
  profile_writer->AddBookmarks(bookmarks_, u"Imported from Firefox");

  // Check that bookmarks have been imported only to account storage.
  EXPECT_EQ(bookmark_model->bookmark_bar_node()->children().size(), 0u);
  EXPECT_EQ(bookmark_model->account_bookmark_bar_node()->children().size(), 2u);
}

std::unique_ptr<TemplateURL> ProfileWriterTest::CreateTemplateURL(
    const std::string& keyword,
    const std::string& url,
    const std::string& short_name) {
  TemplateURLData data;
  data.SetKeyword(base::ASCIIToUTF16(keyword));
  data.SetShortName(base::ASCIIToUTF16(short_name));
  data.SetURL(TemplateURLRef::DisplayURLToURLRef(base::ASCIIToUTF16(url)));
  return std::make_unique<TemplateURL>(data);
}

// Verify that history entries are not duplicated when added twice.
TEST_F(ProfileWriterTest, CheckHistoryAfterWritingDataTwice) {
  profile()->BlockUntilHistoryProcessesPendingRequests();

  CreateHistoryPageEntries();
  scoped_refptr<TestProfileWriter> profile_writer(
      new TestProfileWriter(profile()));
  profile_writer->AddHistoryPage(pages_, history::SOURCE_FIREFOX_IMPORTED);
  VerifyHistoryCount(profile());
  size_t original_history_count = history_count_;
  history_count_ = 0;

  profile_writer->AddHistoryPage(pages_, history::SOURCE_FIREFOX_IMPORTED);
  VerifyHistoryCount(profile());
  EXPECT_EQ(original_history_count, history_count_);
}

TEST_F(ProfileWriterTest, AddKeywords) {
  TemplateURLServiceFactory::GetInstance()->SetTestingFactoryAndUse(
      profile(),
      base::BindRepeating(&TemplateURLServiceFactory::BuildInstanceFor));

  TemplateURLService::OwnedTemplateURLVector keywords;
  keywords.push_back(CreateTemplateURL("key1", "http://key1.com", "n1"));
  // This entry will not be added since it has the same key as an existing
  // keyword.
  keywords.push_back(CreateTemplateURL("key1", "http://key1_1.com", "n1_1"));
  keywords.push_back(CreateTemplateURL("key2", "http://key2.com", "n2"));

  auto profile_writer = base::MakeRefCounted<TestProfileWriter>(profile());
  profile_writer->AddKeywords(std::move(keywords), false);

  TemplateURLService* turl_model =
      TemplateURLServiceFactory::GetForProfile(profile());
  auto turls = turl_model->GetTemplateURLs();
  EXPECT_EQ(turls.size(), 2u);

  EXPECT_EQ(turls[0]->keyword(), u"key1");
  EXPECT_EQ(turls[0]->url(), "http://key1.com");
  EXPECT_EQ(turls[0]->short_name(), u"n1");

  EXPECT_EQ(turls[1]->keyword(), u"key2");
  EXPECT_EQ(turls[1]->url(), "http://key2.com");
  EXPECT_EQ(turls[1]->short_name(), u"n2");
}

TEST_F(ProfileWriterTest, AddPassword) {
  scoped_refptr<TestPasswordStore> store =
      CreateAndUseTestPasswordStore(profile());
  PasswordForm form = MakePasswordForm();

  auto profile_writer = base::MakeRefCounted<TestProfileWriter>(profile());
  profile_writer->AddPasswordForm(form);

  base::RunLoop().RunUntilIdle();
  EXPECT_THAT(GetAllLoginsSync(store.get()).at(form.signon_realm),
              testing::ElementsAre(form));
}

TEST_F(ProfileWriterTest, AddPasswordDisabled) {
  scoped_refptr<TestPasswordStore> store =
      CreateAndUseTestPasswordStore(profile());
  profile()->GetPrefs()->SetBoolean(
      password_manager::prefs::kCredentialsEnableService, false);
  PasswordForm form = MakePasswordForm();

  auto profile_writer = base::MakeRefCounted<TestProfileWriter>(profile());
  profile_writer->AddPasswordForm(form);

  base::RunLoop().RunUntilIdle();
  EXPECT_THAT(GetAllLoginsSync(store.get()), testing::IsEmpty());
}

namespace {

user_data_importer::ImportedBookmarkEntry MakeChromiumBookmark(
    const char* url,
    std::u16string title,
    std::vector<std::u16string> path,
    std::string guid) {
  user_data_importer::ImportedBookmarkEntry entry;
  entry.url = GURL(url);
  entry.title = std::move(title);
  entry.path = std::move(path);
  entry.in_toolbar = !entry.path.empty() && entry.path[0] == u"Bookmarks bar";
  entry.is_folder = false;
  entry.creation_time = base::Time::Now();
  entry.source_guid = std::move(guid);
  return entry;
}

std::vector<user_data_importer::ImportedBookmarkEntry> ChromiumBookmarks() {
  std::vector<user_data_importer::ImportedBookmarkEntry> bookmarks = {
      MakeChromiumBookmark("https://news.example/", u"News", {u"Bookmarks bar"},
                           "a1b2c3d4-0000-4000-8000-000000000001"),
      MakeChromiumBookmark("https://docs.example/", u"Docs",
                           {u"Bookmarks bar", u"Work"},
                           "a1b2c3d4-0000-4000-8000-000000000002"),
      MakeChromiumBookmark("https://food.example/", u"Recipes", {}, ""),
  };
  user_data_importer::ImportedBookmarkEntry empty_folder;
  empty_folder.is_folder = true;
  empty_folder.title = u"Empty";
  empty_folder.path = {u"Bookmarks bar"};
  empty_folder.creation_time = base::Time::Now();
  empty_folder.source_guid = "a1b2c3d4-0000-4000-8000-000000000003";
  bookmarks.push_back(empty_folder);
  return bookmarks;
}

size_t CountNodes(const bookmarks::BookmarkNode* node) {
  size_t count = 0;
  for (const auto& child : node->children()) {
    count += 1 + CountNodes(child.get());
  }
  return count;
}

}  // namespace

TEST_F(ProfileWriterTest, ChromiumImportTwiceAddsNothing) {
  BookmarkModel* model = BookmarkModelFactory::GetForBrowserContext(profile());
  bookmarks::test::WaitForBookmarkModelToLoad(model);
  auto writer = base::MakeRefCounted<TestProfileWriter>(profile());

  EXPECT_EQ(4u, writer->AddBookmarksUnderImportRoot(
                    ChromiumBookmarks(), u"Google Chrome", "chrome/Default"));
  ASSERT_EQ(1u, model->bookmark_bar_node()->children().size());
  const bookmarks::BookmarkNode* root =
      model->bookmark_bar_node()->children()[0].get();
  EXPECT_EQ(u"Google Chrome", root->GetTitle());
  std::string source;
  ASSERT_TRUE(
      root->GetMetaInfo(ProfileWriter::kImportSourceMetaInfoKey, &source));
  EXPECT_EQ("chrome/Default", source);
  // root: "Bookmarks bar" > {News, "Work" > Docs, Empty}, Recipes.
  const size_t nodes = CountNodes(model->root_node());
  EXPECT_EQ(6u, CountNodes(root));

  EXPECT_EQ(0u, writer->AddBookmarksUnderImportRoot(
                    ChromiumBookmarks(), u"Google Chrome", "chrome/Default"));
  EXPECT_EQ(nodes, CountNodes(model->root_node()));
}

TEST_F(ProfileWriterTest, WorkspaceCopyPreservesChangedSourceBookmark) {
  BookmarkModel* model = BookmarkModelFactory::GetForBrowserContext(profile());
  bookmarks::test::WaitForBookmarkModelToLoad(model);
  auto writer = base::MakeRefCounted<TestProfileWriter>(profile());
  auto entries = ChromiumBookmarks();

  EXPECT_EQ(4u, writer->AddBookmarksUnderImportRoot(
                    entries, u"Workspace", "magican/old-profile",
                    /*require_complete_copy=*/true));
  entries[0].title = u"Renamed at the source";
  EXPECT_EQ(1u, writer->AddBookmarksUnderImportRoot(
                    entries, u"Workspace", "magican/old-profile",
                    /*require_complete_copy=*/true));
  EXPECT_EQ(0u, writer->AddBookmarksUnderImportRoot(
                    entries, u"Workspace", "magican/old-profile",
                    /*require_complete_copy=*/true));
}

TEST_F(ProfileWriterTest, ChromiumImportRootFoundAfterRenameAndMove) {
  BookmarkModel* model = BookmarkModelFactory::GetForBrowserContext(profile());
  bookmarks::test::WaitForBookmarkModelToLoad(model);
  auto writer = base::MakeRefCounted<TestProfileWriter>(profile());
  writer->AddBookmarksUnderImportRoot(ChromiumBookmarks(), u"Google Chrome",
                                      "chrome/Default");
  const bookmarks::BookmarkNode* root =
      model->bookmark_bar_node()->children()[0].get();
  model->SetTitle(root, u"From my old browser",
                  bookmarks::metrics::BookmarkEditSource::kUser);
  model->Move(root, model->other_node(), 0);

  std::vector<user_data_importer::ImportedBookmarkEntry> again =
      ChromiumBookmarks();
  again.push_back(MakeChromiumBookmark("https://new.example/", u"New", {},
                                       "a1b2c3d4-0000-4000-8000-000000000009"));
  EXPECT_EQ(1u, writer->AddBookmarksUnderImportRoot(again, u"Google Chrome",
                                                    "chrome/Default"));
  EXPECT_TRUE(model->bookmark_bar_node()->children().empty());
  ASSERT_EQ(1u, model->other_node()->children().size());
  EXPECT_EQ(u"New", root->children().back()->GetTitle());
}

TEST_F(ProfileWriterTest, ChromiumImportDedupesByGuidAndUrl) {
  BookmarkModel* model = BookmarkModelFactory::GetForBrowserContext(profile());
  bookmarks::test::WaitForBookmarkModelToLoad(model);
  auto writer = base::MakeRefCounted<TestProfileWriter>(profile());
  writer->AddBookmarksUnderImportRoot(ChromiumBookmarks(), u"Google Chrome",
                                      "chrome/Default");
  const bookmarks::BookmarkNode* root =
      model->bookmark_bar_node()->children()[0].get();
  const size_t before = CountNodes(root);

  // Same guid, moved and renamed in the source: still known.
  std::vector<user_data_importer::ImportedBookmarkEntry> moved = {
      MakeChromiumBookmark("https://news.example/", u"Renamed news",
                           {u"Elsewhere"},
                           "a1b2c3d4-0000-4000-8000-000000000001"),
      // No guid, same URL in the same folder: already there.
      MakeChromiumBookmark("https://food.example/", u"Recipes", {}, ""),
  };
  EXPECT_EQ(0u, writer->AddBookmarksUnderImportRoot(moved, u"Google Chrome",
                                                    "chrome/Default"));
  EXPECT_EQ(before, CountNodes(root));
}

TEST_F(ProfileWriterTest, ChromiumImportSourcesGetSeparateRoots) {
  BookmarkModel* model = BookmarkModelFactory::GetForBrowserContext(profile());
  bookmarks::test::WaitForBookmarkModelToLoad(model);
  auto writer = base::MakeRefCounted<TestProfileWriter>(profile());
  writer->AddBookmarksUnderImportRoot(ChromiumBookmarks(), u"Google Chrome",
                                      "chrome/Default");
  EXPECT_EQ(4u, writer->AddBookmarksUnderImportRoot(
                    ChromiumBookmarks(), u"Google Chrome", "chrome/Profile 1"));
  ASSERT_EQ(2u, model->bookmark_bar_node()->children().size());
  // Same title, so the second root is uniquified.
  EXPECT_EQ(u"Google Chrome (1)",
            model->bookmark_bar_node()->children()[1]->GetTitle());
}

TEST_F(ProfileWriterTest, ChromiumHomepageBecomesActive) {
  PrefService* prefs = profile()->GetPrefs();
  ASSERT_TRUE(prefs->GetBoolean(prefs::kHomePageIsNewTabPage));
  auto writer = base::MakeRefCounted<TestProfileWriter>(profile());
  writer->AddHomepageAndUseIt(GURL("https://home.example/"));
  EXPECT_EQ("https://home.example/", prefs->GetString(prefs::kHomePage));
  EXPECT_FALSE(prefs->GetBoolean(prefs::kHomePageIsNewTabPage));
}

TEST_F(ProfileWriterTest, ManagedHomepageIsLeftAlone) {
  sync_preferences::TestingPrefServiceSyncable* prefs =
      profile()->GetTestingPrefService();
  prefs->SetManagedPref(prefs::kHomePage,
                        base::Value("https://policy.example/"));
  auto writer = base::MakeRefCounted<TestProfileWriter>(profile());
  writer->AddHomepageAndUseIt(GURL("https://home.example/"));
  EXPECT_EQ("https://policy.example/", prefs->GetString(prefs::kHomePage));
  EXPECT_TRUE(prefs->GetBoolean(prefs::kHomePageIsNewTabPage));
}
