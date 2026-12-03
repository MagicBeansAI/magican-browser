// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/import/safari_import_platform.h"

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::browser_import {

TEST(SafariImportPlatformTest, OnlyOffersDirectImportWithFullDiskAccess) {
  base::ScopedTempDir library;
  ASSERT_TRUE(library.CreateUniqueTempDir());
  const auto safari = library.GetPath().AppendASCII("Safari");
  ASSERT_TRUE(base::CreateDirectory(safari));
  ASSERT_TRUE(base::WriteFile(safari.AppendASCII("History.db"), "fixture"));

  EXPECT_FALSE(DiscoverSafariProfile(library.GetPath(), "unknown"));
  EXPECT_FALSE(DiscoverSafariProfile(library.GetPath(), "missing"));
  const auto safari_profile =
      DiscoverSafariProfile(library.GetPath(), "granted");
  ASSERT_TRUE(safari_profile);
  EXPECT_EQ(safari_profile->services_supported, user_data_importer::HISTORY);
}

}  // namespace magican::browser_import
