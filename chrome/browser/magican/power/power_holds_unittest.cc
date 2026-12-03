// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/power/power_holds.h"

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "build/build_config.h"
#include "testing/gtest/include/gtest/gtest.h"

#if BUILDFLAG(IS_POSIX)
#include <sys/stat.h>
#endif

namespace magican::power {
namespace {

// Desktop's keepawake: prevent_sleep is display(true).idle(true), and the orb
// is display(false).idle(true).
TEST(MagicanPowerHoldsTest, HoldsMatchDesktopAssertions) {
  EXPECT_EQ(device::mojom::WakeLockType::kPreventDisplaySleep,
            WakeLockTypeFor(PowerHold::kPreventSleep));
  EXPECT_EQ(device::mojom::WakeLockType::kPreventAppSuspension,
            WakeLockTypeFor(PowerHold::kVoiceSession));
}

// The poll path. A missing file is an empty document, and an empty document
// keeps Desktop's default (true).
TEST(MagicanPowerHoldsTest, MissingConfigHoldsTheDisplay) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath path = dir.GetPath().AppendASCII("magician.toml");
  EXPECT_EQ(true, PreventSleepHoldForConfigFile(path));
}

TEST(MagicanPowerHoldsTest, PreventSleepFalseReleases) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath path = dir.GetPath().AppendASCII("magician.toml");
  ASSERT_TRUE(base::WriteFile(path, "[general]\nprevent_sleep = false\n"));
  EXPECT_EQ(false, PreventSleepHoldForConfigFile(path));
}

TEST(MagicanPowerHoldsTest, PreventSleepTrueHolds) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath path = dir.GetPath().AppendASCII("magician.toml");
  ASSERT_TRUE(base::WriteFile(path, "[general]\nprevent_sleep = true\n"));
  EXPECT_EQ(true, PreventSleepHoldForConfigFile(path));
}

TEST(MagicanPowerHoldsTest, AMalformedConfigReleases) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath path = dir.GetPath().AppendASCII("magician.toml");
  ASSERT_TRUE(base::WriteFile(path, "[general\n"));
  EXPECT_FALSE(PreventSleepHoldForConfigFile(path).has_value());
}

#if BUILDFLAG(IS_POSIX)
TEST(MagicanPowerHoldsTest, AFifoReleasesWithoutBlocking) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath fifo = dir.GetPath().AppendASCII("magician.toml");
  ASSERT_EQ(0, mkfifo(fifo.value().c_str(), 0600));
  // A blocking open would wait here for a writer forever.
  EXPECT_FALSE(PreventSleepHoldForConfigFile(fifo).has_value());
}

// A regular file where the config directory should be. open() of the child
// returns ENOTDIR, which is not a missing document (X1 r2 I2).
TEST(MagicanPowerHoldsTest, AFileWhereTheConfigDirectoryShouldBeReleases) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath not_a_directory = dir.GetPath().AppendASCII("config");
  ASSERT_TRUE(base::WriteFile(not_a_directory, "not a directory"));
  const base::FilePath child = not_a_directory.AppendASCII("magician.toml");
  EXPECT_FALSE(PreventSleepHoldForConfigFile(child).has_value());
}
#endif

}  // namespace
}  // namespace magican::power
