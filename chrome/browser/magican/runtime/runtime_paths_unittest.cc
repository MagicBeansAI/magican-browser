// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/runtime_paths.h"

#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

constexpr char kHomePath[] = "/Users/someone";

TEST(MagicanRuntimePaths, PrefixDefaultsUnderHome) {
  EXPECT_EQ(InstallPrefixFrom(std::nullopt, base::FilePath(kHomePath)).value(),
            "/Users/someone/.magician");
  EXPECT_EQ(InstallPrefixFrom(std::string(), base::FilePath(kHomePath)).value(),
            "/Users/someone/.magician");
  EXPECT_TRUE(InstallPrefixFrom(std::nullopt, base::FilePath()).empty());
}

TEST(MagicanRuntimePaths, PrefixHonoursAnAbsoluteOverrideOnly) {
  EXPECT_EQ(
      InstallPrefixFrom(std::string("/opt/magician"), base::FilePath(kHomePath))
          .value(),
      "/opt/magician");
  EXPECT_TRUE(
      InstallPrefixFrom(std::string("magician"), base::FilePath(kHomePath))
          .empty());
}

TEST(MagicanRuntimePaths, SupportManifestAndPlist) {
  EXPECT_EQ(InstallManifestPath(base::FilePath(kHomePath)).value(),
            "/Users/someone/Library/Application Support/dev.magician.desktop/"
            "install-manifest.json");
  EXPECT_EQ(LaunchAgentPlistPath(base::FilePath(kHomePath)).value(),
            "/Users/someone/Library/LaunchAgents/"
            "ai.magicbeans.magican.backend.plist");
  EXPECT_TRUE(SupportDirectory(base::FilePath()).empty());
  EXPECT_TRUE(InstallManifestPath(base::FilePath()).empty());
  EXPECT_TRUE(LaunchAgentPlistPath(base::FilePath()).empty());
}

TEST(MagicanRuntimePaths, UserDockerBinDirectories) {
  EXPECT_EQ(UserDockerBinDirectories(base::FilePath(kHomePath)),
            (std::vector<base::FilePath>{
                base::FilePath("/Users/someone/.docker/bin"),
                base::FilePath("/Users/someone/.orbstack/bin"),
                base::FilePath("/Users/someone/.rd/bin")}));
  EXPECT_TRUE(UserDockerBinDirectories(base::FilePath()).empty());
}

}  // namespace
}  // namespace magican::runtime
