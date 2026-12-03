// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/permission_rules_linux.h"

#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::os {
namespace {

TEST(MagicanLinuxPermissionRulesTest, A11yNeedsAnOwnedBusAndAnAnswer) {
  EXPECT_EQ(PermissionGrant::kUnknown, A11yGrantFor(false, std::nullopt));
  EXPECT_EQ(PermissionGrant::kUnknown, A11yGrantFor(false, true));
  EXPECT_EQ(PermissionGrant::kUnknown, A11yGrantFor(true, std::nullopt));
  EXPECT_EQ(PermissionGrant::kGranted, A11yGrantFor(true, true));
  EXPECT_EQ(PermissionGrant::kMissing, A11yGrantFor(true, false));
}

TEST(MagicanLinuxPermissionRulesTest, ScreenRecordingPerSession) {
  EXPECT_EQ(PermissionGrant::kGranted,
            ScreenRecordingGrantFor(DisplaySession::kX11, true, false));
  EXPECT_EQ(PermissionGrant::kUnknown,
            ScreenRecordingGrantFor(DisplaySession::kX11, false, true));
  EXPECT_EQ(PermissionGrant::kGranted,
            ScreenRecordingGrantFor(DisplaySession::kWayland, false, true));
  // Never kMissing on Wayland: nobody asked the user yet.
  EXPECT_EQ(PermissionGrant::kUnknown,
            ScreenRecordingGrantFor(DisplaySession::kWayland, true, false));
  EXPECT_EQ(PermissionGrant::kUnknown,
            ScreenRecordingGrantFor(DisplaySession::kOther, true, true));
}

TEST(MagicanLinuxPermissionRulesTest, InputMonitoringIsUnsupportedOnWayland) {
  const auto wayland = InputMonitoringFor(DisplaySession::kWayland, true);
  ASSERT_FALSE(wayland.has_value());
  EXPECT_EQ(OsError::kUnsupported, wayland.error().code);
  EXPECT_EQ(PermissionGrant::kGranted,
            InputMonitoringFor(DisplaySession::kX11, true).value());
  EXPECT_EQ(PermissionGrant::kMissing,
            InputMonitoringFor(DisplaySession::kX11, false).value());
  EXPECT_EQ(PermissionGrant::kUnknown,
            InputMonitoringFor(DisplaySession::kX11, std::nullopt).value());
  EXPECT_EQ(PermissionGrant::kUnknown,
            InputMonitoringFor(DisplaySession::kOther, true).value());
}

TEST(MagicanLinuxPermissionRulesTest, AudioSocketsDefaultToTheRuntimeDir) {
  EXPECT_EQ(
      (std::vector<base::FilePath>{
          base::FilePath("/run/user/1000/pipewire-0"),
          base::FilePath("/run/user/1000/pulse/native")}),
      AudioSocketCandidates("/run/user/1000", std::nullopt, std::nullopt));
  EXPECT_TRUE(
      AudioSocketCandidates(std::nullopt, std::nullopt, std::nullopt).empty());
  EXPECT_TRUE(
      AudioSocketCandidates("relative", std::nullopt, std::nullopt).empty());
}

TEST(MagicanLinuxPermissionRulesTest, AudioSocketsHonourTheEnvironment) {
  EXPECT_EQ(
      (std::vector<base::FilePath>{base::FilePath("/run/user/1000/pipewire-1"),
                                   base::FilePath("/tmp/pulse.sock")}),
      AudioSocketCandidates("/run/user/1000", "unix:/tmp/pulse.sock",
                            "pipewire-1"));
  EXPECT_EQ(
      (std::vector<base::FilePath>{base::FilePath("/srv/pw"),
                                   base::FilePath("/a"), base::FilePath("/b")}),
      AudioSocketCandidates("/run/user/1000", "unix:/a tcp:host /b",
                            "/srv/pw"));
  // A remote-only PULSE_SERVER and a path-like relative remote add nothing.
  EXPECT_TRUE(
      AudioSocketCandidates("/run/user/1000", "tcp:host:4713", "sub/dir")
          .empty());
  EXPECT_TRUE(
      AudioSocketCandidates("/run/user/1000", "tcp:host", "..").empty());
}

TEST(MagicanLinuxPermissionRulesTest, CuaDriverCandidatesFollowMagician) {
  EXPECT_EQ(
      (std::vector<base::FilePath>{
          base::FilePath("/opt/cua/cua-driver"),
          base::FilePath("/usr/local/bin/cua-driver"),
          base::FilePath("/usr/bin/cua-driver"),
          base::FilePath("/home/u/.local/bin/cua-driver")}),
      CuaDriverCandidates("/opt/cua/cua-driver", "/usr/local/bin:/usr/bin",
                          base::FilePath("/home/u")));
  // An empty PATH entry is the working directory; a relative home adds
  // nothing.
  EXPECT_EQ((std::vector<base::FilePath>{base::FilePath("/bin/cua-driver"),
                                         base::FilePath("cua-driver")}),
            CuaDriverCandidates("", "/bin:", base::FilePath("relative")));
  EXPECT_TRUE(CuaDriverCandidates(std::nullopt, std::nullopt, base::FilePath())
                  .empty());
}

}  // namespace
}  // namespace magican::os
