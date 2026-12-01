// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/data_root.h"

#include "testing/gtest/include/gtest/gtest.h"

// Contract v1 §1.2.
namespace magican::automation {
namespace {

// A function, not a global: a namespace-scope FilePath has an exit-time
// destructor, which -Wexit-time-destructors rejects.
base::FilePath Home() {
  return base::FilePath("/Users/someone");
}

TEST(MagicanDataRootTest, RootDirWins) {
  EXPECT_EQ(base::FilePath("/data/root"),
            DefaultDataRoot(" /data/root ", "/data/storage", Home()));
}

TEST(MagicanDataRootTest, StoragePathIsTheLegacyKey) {
  EXPECT_EQ(base::FilePath("/data/storage"),
            DefaultDataRoot(std::nullopt, "/data/storage", Home()));
  // An empty or blank key counts as unset.
  EXPECT_EQ(base::FilePath("/data/storage"),
            DefaultDataRoot("  ", "/data/storage", Home()));
}

TEST(MagicanDataRootTest, HomeFallback) {
  EXPECT_EQ(base::FilePath("/Users/someone/MagicianNotes"),
            DefaultDataRoot(std::nullopt, "", Home()));
  EXPECT_TRUE(
      DefaultDataRoot(std::nullopt, std::nullopt, base::FilePath()).empty());
}

TEST(MagicanDataRootTest, SocketPath) {
  EXPECT_EQ(base::FilePath("/Users/someone/MagicianNotes/run/browser.sock"),
            SocketPathIn(base::FilePath("/Users/someone/MagicianNotes")));
  EXPECT_TRUE(SocketPathIn(base::FilePath()).empty());
}

}  // namespace
}  // namespace magican::automation
