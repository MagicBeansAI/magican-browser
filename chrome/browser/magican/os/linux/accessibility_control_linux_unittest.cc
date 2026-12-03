// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/accessibility_control_linux.h"

#include <string>
#include <vector>

#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/time/time.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::os {
namespace {

TEST(MagicanLinuxAccessibilityControlTest, EmbeddedArgvHasNoBundleId) {
  const auto command = LinuxAccessibilityControl().EmbeddedDriverCommand(
      base::FilePath("/opt/cua/cua-driver"), base::FilePath("/run/cua.sock"),
      base::FilePath("/run/cua.pid"));
  ASSERT_TRUE(command.has_value());
  EXPECT_EQ((std::vector<std::string>{
                "/opt/cua/cua-driver", "serve", "--embedded", "--no-overlay",
                "--socket", "/run/cua.sock", "--pid-file", "/run/cua.pid",
                "--permission-mode", "standard"}),
            command->argv.argv());
  EXPECT_EQ(base::Seconds(8), command->timeout);
}

TEST(MagicanLinuxAccessibilityControlTest, ProbeArgvMatchesMacOS) {
  const base::FilePath driver("/opt/cua/cua-driver");
  const auto status = LinuxAccessibilityControl().DriverProbeCommand(
      driver, DriverProbe::kStatus, base::Seconds(5));
  ASSERT_TRUE(status.has_value());
  EXPECT_EQ((std::vector<std::string>{driver.value(), "status"}),
            status->argv.argv());
  EXPECT_EQ(base::Seconds(5), status->timeout);
  const auto tools = LinuxAccessibilityControl().DriverProbeCommand(
      driver, DriverProbe::kListTools, base::Seconds(2));
  ASSERT_TRUE(tools.has_value());
  EXPECT_EQ((std::vector<std::string>{driver.value(), "list-tools"}),
            tools->argv.argv());
}

}  // namespace
}  // namespace magican::os
