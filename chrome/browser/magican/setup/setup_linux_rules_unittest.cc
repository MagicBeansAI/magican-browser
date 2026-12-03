// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/setup/setup_linux_rules.h"

#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "chrome/browser/magican/os/permission_status.h"
#include "chrome/browser/magican/setup/setup_shared.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::setup {
namespace {

TEST(MagicanSetupLinuxRulesTest, RowIdsAreUniqueAndFindable) {
  std::set<std::string_view> seen;
  for (const LinuxRow& row : LinuxRows()) {
    EXPECT_TRUE(seen.insert(row.id).second) << row.id;
    ASSERT_NE(FindLinuxRow(row.id), nullptr);
    EXPECT_EQ(FindLinuxRow(row.id)->id, row.id);
    EXPECT_FALSE(row.note.empty()) << row.id;
  }
  EXPECT_EQ(FindLinuxRow("browser_full_disk_access"), nullptr);
  EXPECT_EQ(FindLinuxRow("helper_speech_recognition"), nullptr);
  EXPECT_EQ(FindLinuxRow(""), nullptr);
}

TEST(MagicanSetupLinuxRulesTest, OnlyAccessibilityAndScreenRecordingAskTheOs) {
  for (const LinuxRow& row : LinuxRows()) {
    const bool asks = row.id == kAccessibilityRowId ||
                      row.id == "browser_screen_recording";
    EXPECT_EQ(row.request, asks) << row.id;
  }
}

TEST(MagicanSetupLinuxRulesTest, AccessibilityRowSaysItIsSessionWide) {
  const LinuxRow* row = FindLinuxRow(kAccessibilityRowId);
  ASSERT_NE(row, nullptr);
  EXPECT_EQ(row->source, LinuxRowSource::kPermission);
  EXPECT_EQ(row->kind, os::PermissionKind::kAccessibility);
  EXPECT_TRUE(row->request);
  // C1's condition for the flip: the text says it is the whole desktop
  // session, and that it happens only on a click.
  EXPECT_NE(row->note.find("whole desktop session"), std::string_view::npos);
  EXPECT_NE(row->note.find("only when you click"), std::string_view::npos);
}

TEST(MagicanSetupLinuxRulesTest, PermissionWordsAreTheThreeWords) {
  EXPECT_EQ(PermissionWord(os::PermissionGrant::kGranted), "granted");
  EXPECT_EQ(PermissionWord(os::PermissionGrant::kMissing), "missing");
  EXPECT_EQ(PermissionWord(os::PermissionGrant::kUnknown), "unknown");
  EXPECT_EQ(PermissionWord(base::unexpected(
                os::OsFailure{os::OsError::kUnsupported, {}})),
            "unknown");
}

TEST(MagicanSetupLinuxRulesTest, CredentialStoreWord) {
  EXPECT_EQ(CredentialStoreWord(true, true, false), "granted");
  EXPECT_EQ(CredentialStoreWord(true, false, true), "granted");
  EXPECT_EQ(CredentialStoreWord(true, false, false), "missing");
  EXPECT_EQ(CredentialStoreWord(false, false, false), "unknown");
}

TEST(MagicanSetupLinuxRulesTest, LoginItemWord) {
  EXPECT_EQ(LoginItemWord(true), "granted");
  EXPECT_EQ(LoginItemWord(false), "missing");
  EXPECT_EQ(LoginItemWord(std::nullopt), "unknown");
}

TEST(MagicanSetupLinuxRulesTest, LoginItemRowIsAToggleNotAnOsRequest) {
  const LinuxRow* row = FindLinuxRow("browser_login_item");
  ASSERT_NE(row, nullptr);
  EXPECT_EQ(row->source, LinuxRowSource::kLoginItem);
  EXPECT_FALSE(row->request);
  EXPECT_NE(row->note.find("needs a tray"), std::string_view::npos);
}

TEST(MagicanSetupLinuxRulesTest, CuaDriverDirectoriesAreOrderedAndDeduped) {
  const auto directories = CuaDriverDirectories(
      base::FilePath("/home/u"), "/usr/bin::/opt/x/bin:relative:/usr/bin");
  ASSERT_EQ(directories.size(), 4u);
  EXPECT_EQ(directories[0], base::FilePath("/home/u/.local/bin"));
  EXPECT_EQ(directories[1], base::FilePath("/usr/bin"));
  EXPECT_EQ(directories[2], base::FilePath("/opt/x/bin"));
  EXPECT_EQ(directories[3], base::FilePath("/usr/local/bin"));
}

TEST(MagicanSetupLinuxRulesTest, CuaDriverDirectoriesWithoutHomeOrPath) {
  const auto directories = CuaDriverDirectories(base::FilePath(), "");
  ASSERT_EQ(directories.size(), 2u);
  EXPECT_EQ(directories[0], base::FilePath("/usr/local/bin"));
  EXPECT_EQ(directories[1], base::FilePath("/usr/bin"));
}

TEST(MagicanSetupLinuxRulesTest, CuaDriverWord) {
  const auto directories = CuaDriverDirectories(base::FilePath("/home/u"), "");
  EXPECT_EQ(CuaDriverWord(directories,
                          [](const base::FilePath& path) {
                            return path ==
                                   base::FilePath("/home/u/.local/bin/cua-driver");
                          }),
            "granted");
  EXPECT_EQ(CuaDriverWord(directories,
                          [](const base::FilePath&) { return false; }),
            "missing");
  EXPECT_EQ(CuaDriverWord({}, [](const base::FilePath&) { return true; }),
            "missing");
}

}  // namespace
}  // namespace magican::setup
