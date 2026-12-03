// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings/settings_store.h"

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "build/build_config.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::settings {
namespace {

base::FilePath Home() {
  return base::FilePath("/Users/someone");
}

TEST(MagicanSettingsStore, ConfigPathFollowsTheManifest) {
  EXPECT_EQ(
      base::FilePath("/Users/someone/Library/Application "
                     "Support/dev.magician.desktop/config/magician.toml"),
      ConfigPathForHome(Home(), "macos"));
  EXPECT_EQ(base::FilePath("/Users/someone/.config/magician/config/magician.toml"),
            ConfigPathForHome(Home(), "linux"));
  EXPECT_TRUE(ConfigPathForHome(base::FilePath(), "macos").empty());
  EXPECT_TRUE(ConfigPathForHome(Home(), "windows").empty());
}

TEST(MagicanSettingsStore, CurrentOsNameNamesThisBuild) {
#if BUILDFLAG(IS_MAC)
  EXPECT_EQ("macos", CurrentOsName());
#elif BUILDFLAG(IS_LINUX)
  EXPECT_EQ("linux", CurrentOsName());
#else
  EXPECT_TRUE(CurrentOsName().empty());
  EXPECT_TRUE(ConfigPathForHome(Home(), CurrentOsName()).empty());
#endif
}

TEST(MagicanSettingsStore, SocketPathIsTheSupportRunDir) {
  EXPECT_EQ(
      base::FilePath("/Users/someone/Library/Application "
                     "Support/dev.magician.desktop/run/settings.sock"),
      SettingsSocketForHome(Home(), "macos"));
  EXPECT_EQ(base::FilePath("/Users/someone/.config/magician/run/settings.sock"),
            SettingsSocketForHome(Home(), "linux"));
  EXPECT_TRUE(SettingsSocketForHome(base::FilePath(), "linux").empty());
}

TEST(MagicanSettingsStore, AtomicWriteLeavesNoTempFile) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath path = dir.GetPath().Append("config").Append("magician.toml");
  auto stored = SetDocument(path, "[general]\nprevent_sleep = false\n",
                            base::FilePath());
  ASSERT_TRUE(stored.has_value()) << DocumentErrorText(stored.error());
  EXPECT_FALSE(base::PathExists(path.ReplaceExtension("toml.tmp")));
  std::string disk;
  ASSERT_TRUE(base::ReadFileToString(path, &disk));
  EXPECT_EQ(disk, stored->document);
  EXPECT_NE(disk.find("prevent_sleep = false"), std::string::npos);
}

TEST(MagicanSettingsStore, RejectedDocumentIsNotWritten) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath path = dir.GetPath().Append("magician.toml");
  auto stored = SetDocument(
      path, "[host_gateway]\nmacos_presence_host_bin = \"/tmp/presence-host\"\n",
      base::FilePath());
  ASSERT_FALSE(stored.has_value());
  EXPECT_EQ(stored.error(), DocumentError::kPresenceHelper);
  EXPECT_FALSE(base::PathExists(path));
  EXPECT_FALSE(base::PathExists(path.ReplaceExtension("toml.tmp")));
}

TEST(MagicanSettingsStore, SetKeepsOnDiskApiKeys) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath path = dir.GetPath().Append("magician.toml");
  ASSERT_TRUE(base::WriteFile(
      path, "[general]\nprevent_sleep = true\n\n[api_keys]\nopenai_api_key = \"sk-live\"\n"));
  auto stored = SetDocument(path, "[general]\nprevent_sleep = false\n",
                            base::FilePath());
  ASSERT_TRUE(stored.has_value()) << DocumentErrorText(stored.error());
  std::string disk;
  ASSERT_TRUE(base::ReadFileToString(path, &disk));
  EXPECT_NE(disk.find("sk-live"), std::string::npos);
  EXPECT_NE(disk.find("prevent_sleep = false"), std::string::npos);
  EXPECT_FALSE(base::PathExists(path.ReplaceExtension("toml.tmp")));
}

}  // namespace
}  // namespace magican::settings
