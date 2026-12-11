// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/browser_ui/magican_about_versions.h"

#include <string>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::browser_ui {

TEST(MagicanAboutVersionsTest, RejectsTokensThatAreNotAVersion) {
  EXPECT_EQ("0.1.92", NormalizeVersionToken("  0.1.92\n"));
  EXPECT_EQ("8f3c2a10-1b04-4c2a-9d11-001122334455",
            NormalizeVersionToken("8f3c2a10-1b04-4c2a-9d11-001122334455"));
  EXPECT_TRUE(NormalizeVersionToken("").empty());
  EXPECT_TRUE(NormalizeVersionToken("1.0 with spaces").empty());
  EXPECT_TRUE(NormalizeVersionToken(std::string(129, 'a')).empty());
  EXPECT_TRUE(NormalizeVersionToken("../secret").empty());
}

TEST(MagicanAboutVersionsTest, ReadsEngineAndBuildFromHealth) {
  constexpr std::string_view kBody = R"({
    "version": "0.7.0",
    "versions": {"magician": "0.7.4", "magician_api": "0.3.1", "desktop": null},
    "backend_version": "0.7.4",
    "stack_headroom": {
      "build_identity": {
        "format": "macho_uuid",
        "value": "8f3c2a10-1b04-4c2a-9d11-001122334455",
        "package_version": "0.7.4"
      }
    }
  })";
  const MagicanAboutVersions versions = VersionsFromHealthBody(kBody);
  EXPECT_TRUE(versions.ui.empty());
  EXPECT_EQ("0.7.4", versions.engine);
  EXPECT_EQ("8f3c2a10-1b04-4c2a-9d11-001122334455", versions.build);
  const base::DictValue dict = MagicanAboutVersionDict(versions);
  EXPECT_EQ("", *dict.FindString("ui"));
  EXPECT_EQ("0.7.4", *dict.FindString("engine"));
  EXPECT_EQ("8f3c2a10-1b04-4c2a-9d11-001122334455", *dict.FindString("build"));
}

TEST(MagicanAboutVersionsTest, FallsBackToTopLevelVersionAndSkipsAMissingBuild) {
  constexpr std::string_view kBody = R"({
    "version": "0.7.1",
    "versions": {"magician": null},
    "backend_version": "0.7.1",
    "stack_headroom": {"build_identity": {"value": null, "package_version": "0.7.1"}}
  })";
  const MagicanAboutVersions versions = VersionsFromHealthBody(kBody);
  EXPECT_EQ("0.7.1", versions.engine);
  EXPECT_TRUE(versions.build.empty());
}

TEST(MagicanAboutVersionsTest, EmptyHealthLeavesEngineAndBuildUnknown) {
  const MagicanAboutVersions versions = VersionsFromHealthBody("not-json");
  EXPECT_TRUE(versions.ui.empty());
  EXPECT_TRUE(versions.engine.empty());
  EXPECT_TRUE(versions.build.empty());
}

}  // namespace magican::browser_ui
