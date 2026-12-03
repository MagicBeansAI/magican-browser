// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/utility/importer/safari_importer.h"

#include <stddef.h>
#include <stdint.h>

#include <array>
#include <string>

#include "base/compiler_specific.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/path_service.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/common/chrome_paths.h"
#include "chrome/common/importer/importer_bridge.h"
#include "chrome/common/importer/safari_importer_utils.h"
#include "chrome/utility/importer/safari_importer.h"
#include "components/favicon_base/favicon_usage_data.h"
#include "components/user_data_importer/common/imported_bookmark_entry.h"
#include "sql/database.h"
#include "testing/platform_test.h"

namespace {

struct BookmarkData {
  bool in_toolbar;
  GURL url;
  // We store the path with levels of nesting delimited by forward slashes.
  std::u16string path;
  std::u16string title;
};

}  // namespace

// In order to test the Safari import functionality effectively, we store a
// simulated Library directory containing dummy data files in the same
// structure as ~/Library in the Chrome test data directory.
// This function returns the path to that directory.
base::FilePath GetTestSafariLibraryPath(const std::string& suffix) {
  base::FilePath test_dir;
  base::PathService::Get(chrome::DIR_TEST_DATA, &test_dir);

  // Our simulated ~/Library directory
  return
      test_dir.AppendASCII("import").AppendASCII("safari").AppendASCII(suffix);
}

class SafariImporterTest : public PlatformTest {
 public:
  SafariImporter* GetSafariImporter() {
    return GetSafariImporterWithPathSuffix("default");
  }

  SafariImporter* GetSafariImporterWithPathSuffix(const std::string& suffix) {
    base::FilePath test_library_dir = GetTestSafariLibraryPath(suffix);
    CHECK(base::PathExists(test_library_dir));
    return new SafariImporter(test_library_dir);
  }
};

TEST_F(SafariImporterTest, BookmarkImport) {
  // Expected results
  const auto kImportedBookmarksData = std::to_array<BookmarkData>({
      {true, GURL("http://www.apple.com/"), u"Toolbar/", u"Apple"},
      {true, GURL("http://www.yahoo.com/"), u"Toolbar/", u"Yahoo!"},
      {true, GURL("http://www.cnn.com/"), u"Toolbar/News", u"CNN"},
      {true, GURL("http://www.nytimes.com/"), u"Toolbar/News",
       u"The New York Times"},
      {false, GURL("http://www.reddit.com/"), std::u16string(),
       u"reddit.com: what's new online!"},
      {false, GURL(), std::u16string(), u"Empty Folder"},
      {false, GURL("http://www.webkit.org/blog/"), std::u16string(),
       u"Surfin' Safari - The WebKit Blog"},
  });

  scoped_refptr<SafariImporter> importer(GetSafariImporter());
  std::vector<user_data_importer::ImportedBookmarkEntry> bookmarks;
  importer->ParseBookmarks(u"Toolbar", &bookmarks);
  size_t num_bookmarks = bookmarks.size();
  ASSERT_EQ(std::size(kImportedBookmarksData), num_bookmarks);

  for (size_t i = 0; i < num_bookmarks; ++i) {
    user_data_importer::ImportedBookmarkEntry& entry = bookmarks[i];
    EXPECT_EQ(kImportedBookmarksData[i].in_toolbar, entry.in_toolbar);
    EXPECT_EQ(kImportedBookmarksData[i].url, entry.url);

    std::vector<std::u16string> path =
        base::SplitString(kImportedBookmarksData[i].path, u"/",
                          base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
    ASSERT_EQ(path.size(), entry.path.size());
    for (size_t j = 0; j < path.size(); ++j) {
      EXPECT_EQ(path[j], entry.path[j]);
    }

    EXPECT_EQ(kImportedBookmarksData[i].title, entry.title);
  }
}

TEST_F(SafariImporterTest, BookmarkImportWithEmptyBookmarksMenu) {
  // Expected results.
  const auto kImportedBookmarksData = std::to_array<BookmarkData>({
      {true, GURL("http://www.apple.com/"), u"Toolbar/", u"Apple"},
      {true, GURL("http://www.yahoo.com/"), u"Toolbar/", u"Yahoo!"},
      {true, GURL("http://www.cnn.com/"), u"Toolbar/News", u"CNN"},
      {true, GURL("http://www.nytimes.com/"), u"Toolbar/News",
       u"The New York Times"},
      {false, GURL("http://www.webkit.org/blog/"), std::u16string(),
       u"Surfin' Safari - The WebKit Blog"},
  });

  scoped_refptr<SafariImporter> importer(
      GetSafariImporterWithPathSuffix("empty_bookmarks_menu"));
  std::vector<user_data_importer::ImportedBookmarkEntry> bookmarks;
  importer->ParseBookmarks(u"Toolbar", &bookmarks);
  size_t num_bookmarks = bookmarks.size();
  ASSERT_EQ(std::size(kImportedBookmarksData), num_bookmarks);

  for (size_t i = 0; i < num_bookmarks; ++i) {
    user_data_importer::ImportedBookmarkEntry& entry = bookmarks[i];
    EXPECT_EQ(kImportedBookmarksData[i].in_toolbar, entry.in_toolbar);
    EXPECT_EQ(kImportedBookmarksData[i].url, entry.url);

    std::vector<std::u16string> path =
        base::SplitString(kImportedBookmarksData[i].path, u"/",
                          base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
    ASSERT_EQ(path.size(), entry.path.size());
    for (size_t j = 0; j < path.size(); ++j) {
      EXPECT_EQ(path[j], entry.path[j]);
    }

    EXPECT_EQ(kImportedBookmarksData[i].title, entry.title);
  }
}

TEST_F(SafariImporterTest, CanImport) {
  uint16_t items = user_data_importer::NONE;
  EXPECT_TRUE(SafariImporterCanImport(
      GetTestSafariLibraryPath("default"), &items));
  EXPECT_EQ(items, user_data_importer::FAVORITES);

  // Check that we don't import anything from a bogus library directory.
  base::ScopedTempDir fake_library_dir;
  ASSERT_TRUE(fake_library_dir.CreateUniqueTempDir());
  EXPECT_FALSE(SafariImporterCanImport(fake_library_dir.GetPath(), &items));
}

TEST_F(SafariImporterTest, HistoryImport) {
  base::ScopedTempDir library;
  base::ScopedTempDir snapshots;
  ASSERT_TRUE(library.CreateUniqueTempDir());
  ASSERT_TRUE(snapshots.CreateUniqueTempDir());
  const auto safari = library.GetPath().AppendASCII("Safari");
  ASSERT_TRUE(base::CreateDirectory(safari));
  sql::Database db(sql::Database::Tag("SafariImportTest"));
  ASSERT_TRUE(db.Open(safari.AppendASCII("History.db")));
  ASSERT_TRUE(db.Execute("PRAGMA journal_mode=WAL"));
  ASSERT_TRUE(db.Execute("CREATE TABLE history_items(id INTEGER, url TEXT)"));
  ASSERT_TRUE(db.Execute(
      "CREATE TABLE history_visits(history_item INTEGER, visit_time REAL, "
      "title TEXT, load_successful INTEGER, redirect_source INTEGER, "
      "redirect_destination INTEGER)"));
  ASSERT_TRUE(db.Execute(
      "INSERT INTO history_items VALUES (1, 'https://example.test/'), "
      "(2, 'https://redirect.test/'), (3, 'https://failed.test/')"));
  ASSERT_TRUE(db.Execute("INSERT INTO history_visits VALUES "
                         "(1, 12.25, 'Example', 1, NULL, NULL), "
                         "(1, 0, 'Older', 1, 0, 0), "
                         "(1, 50, 'Destination', 1, 1, NULL), "
                         "(2, 49, 'Redirect', 1, NULL, 1), "
                         "(3, 51, 'Failed', 0, NULL, NULL)"));
  uint16_t items = 0;
  ASSERT_TRUE(SafariImporterCanImport(library.GetPath(), &items));
  EXPECT_EQ(items, user_data_importer::HISTORY);
  scoped_refptr<SafariImporter> importer(new SafariImporter(library.GetPath()));
  const auto rows = importer->ReadHistory(snapshots.GetPath());
  ASSERT_TRUE(rows);
  ASSERT_EQ(rows->size(), 1u);
  EXPECT_EQ((*rows)[0].url, GURL("https://example.test/"));
  EXPECT_EQ((*rows)[0].title, u"Example");
  EXPECT_EQ((*rows)[0].visit_count, 2);
  EXPECT_EQ((*rows)[0].last_visit,
            base::Time::FromSecondsSinceUnixEpoch(978307212.25));
}
