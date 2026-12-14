// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "base/files/file_path.h"
#include "base/time/time.h"
#include "chrome/common/importer/profile_import.mojom.h"
#include "chrome/common/importer/profile_import_process_param_traits_macros.h"
#include "components/user_data_importer/common/imported_bookmark_entry.h"
#include "components/user_data_importer/common/importer_data_types.h"
#include "mojo/public/cpp/test_support/test_utils.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace {

// Everything the Chromium importer reads from SourceProfile must survive the
// trip to the import process.
TEST(ProfileImportTraitsTest, ChromiumSourceProfileRoundTrip) {
  user_data_importer::SourceProfile in;
  in.importer_name = u"Google Chrome";
  in.importer_type = user_data_importer::TYPE_CHROMIUM;
  in.source_path = base::FilePath(FILE_PATH_LITERAL("/fixture/Profile 3"));
  in.services_supported =
      user_data_importer::FAVORITES | user_data_importer::HISTORY;
  in.profile = u"Work";
  in.browser_id = "chrome";
  in.profile_dir = "Profile 3";
  in.account_label = u"a@example.com";
  in.require_complete_copy = true;
  in.bookmarks_watermark = base::Time::FromSecondsSinceUnixEpoch(1'700'000'000);
  in.history_watermark = base::Time::FromSecondsSinceUnixEpoch(1'700'000'100);
  in.snapshot_dir =
      base::FilePath(FILE_PATH_LITERAL("/tmp/magican_chromium_import_x"));
  // Browser-only fields are not sent.
  in.last_used = true;
  in.source_running = true;

  user_data_importer::SourceProfile out;
  ASSERT_TRUE(mojo::test::SerializeAndDeserialize<chrome::mojom::SourceProfile>(
      in, out));
  EXPECT_EQ(in.importer_name, out.importer_name);
  EXPECT_EQ(in.importer_type, out.importer_type);
  EXPECT_EQ(in.source_path, out.source_path);
  EXPECT_EQ(in.services_supported, out.services_supported);
  EXPECT_EQ(u"Work", out.profile);
  EXPECT_EQ("chrome", out.browser_id);
  EXPECT_EQ("Profile 3", out.profile_dir);
  EXPECT_EQ(in.account_label, out.account_label);
  EXPECT_EQ(in.bookmarks_watermark, out.bookmarks_watermark);
  EXPECT_EQ(in.require_complete_copy, out.require_complete_copy);
  EXPECT_EQ(in.history_watermark, out.history_watermark);
  EXPECT_EQ(in.snapshot_dir, out.snapshot_dir);
  EXPECT_FALSE(out.last_used);
  EXPECT_FALSE(out.source_running);
}

TEST(ProfileImportTraitsTest, BookmarkSourceGuidRoundTrip) {
  user_data_importer::ImportedBookmarkEntry in;
  in.url = GURL("https://example.com/");
  in.title = u"Example";
  in.source_guid = "a1b2c3d4-0000-4000-8000-000000000001";
  user_data_importer::ImportedBookmarkEntry out;
  ASSERT_TRUE(
      mojo::test::SerializeAndDeserialize<chrome::mojom::ImportedBookmarkEntry>(
          in, out));
  EXPECT_EQ(in.source_guid, out.source_guid);
  EXPECT_EQ(in.url, out.url);
}

}  // namespace
