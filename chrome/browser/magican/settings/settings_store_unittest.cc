// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings/settings_store.h"

#include <string>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "build/build_config.h"
#include "testing/gtest/include/gtest/gtest.h"

#if BUILDFLAG(IS_POSIX)
#include <sys/stat.h>
#endif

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

TEST(MagicanSettingsStore, ReadsOnlyARegularFileWithinTheCap) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath path = dir.GetPath().AppendASCII("magician.toml");
  EXPECT_EQ(std::string(), ReadConfigFile(path).value_or("x"));

  ASSERT_TRUE(base::WriteFile(path, "[general]\nprevent_sleep = false\n"));
  EXPECT_EQ("[general]\nprevent_sleep = false\n",
            ReadConfigFile(path).value_or(""));

  ASSERT_TRUE(
      base::WriteFile(path, std::string(kMaxSettingsDocumentBytes + 1, '#')));
  EXPECT_EQ(DocumentError::kTooLarge, ReadConfigFile(path).error());

  const base::FilePath directory = dir.GetPath().AppendASCII("dir.toml");
  ASSERT_TRUE(base::CreateDirectory(directory));
  EXPECT_EQ(DocumentError::kIo, ReadConfigFile(directory).error());

  // A file sitting where the config directory should be. open() of the
  // child path returns ENOTDIR. That is not a missing document.
  const base::FilePath not_a_directory = dir.GetPath().AppendASCII("config");
  ASSERT_TRUE(base::WriteFile(not_a_directory, "not a directory"));
  const base::FilePath child = not_a_directory.AppendASCII("magician.toml");
  EXPECT_EQ(DocumentError::kIo, ReadConfigFile(child).error());
}

#if BUILDFLAG(IS_POSIX)
TEST(MagicanSettingsStore, AFifoIsRefusedWithoutBlocking) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath fifo = dir.GetPath().AppendASCII("magician.toml");
  ASSERT_EQ(0, mkfifo(fifo.value().c_str(), 0600));
  // A blocking open would wait here for a writer forever.
  EXPECT_EQ(DocumentError::kIo, ReadConfigFile(fifo).error());
}
#endif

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
