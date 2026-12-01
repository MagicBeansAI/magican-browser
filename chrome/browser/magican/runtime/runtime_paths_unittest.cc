// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/runtime_paths.h"

#include <optional>
#include <string>

#include "base/files/file_path.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

const base::FilePath kHome("/Users/someone");

TEST(MagicanRuntimePaths, PrefixDefaultsUnderHome) {
  EXPECT_EQ(InstallPrefixFrom(std::nullopt, kHome).value(),
            "/Users/someone/.magician");
  EXPECT_EQ(InstallPrefixFrom(std::string(), kHome).value(),
            "/Users/someone/.magician");
  EXPECT_TRUE(InstallPrefixFrom(std::nullopt, base::FilePath()).empty());
}

TEST(MagicanRuntimePaths, PrefixHonoursAnAbsoluteOverrideOnly) {
  EXPECT_EQ(InstallPrefixFrom(std::string("/opt/magician"), kHome).value(),
            "/opt/magician");
  EXPECT_TRUE(InstallPrefixFrom(std::string("magician"), kHome).empty());
}

TEST(MagicanRuntimePaths, SupportManifestAndPlist) {
  EXPECT_EQ(InstallManifestPath(kHome).value(),
            "/Users/someone/Library/Application Support/dev.magician.desktop/"
            "install-manifest.json");
  EXPECT_EQ(LaunchAgentPlistPath(kHome).value(),
            "/Users/someone/Library/LaunchAgents/"
            "ai.magicbeans.magican.backend.plist");
  EXPECT_TRUE(SupportDirectory(base::FilePath()).empty());
  EXPECT_TRUE(InstallManifestPath(base::FilePath()).empty());
  EXPECT_TRUE(LaunchAgentPlistPath(base::FilePath()).empty());
}

}  // namespace
}  // namespace magican::runtime
