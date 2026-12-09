// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/common/private_run_dir.h"

#include <sys/stat.h>

#include <string>
#include <string_view>

#include "base/base_paths.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/json/json_reader.h"
#include "base/path_service.h"
#include "base/strings/string_split.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican {
namespace {

TEST(PrivateRunDirectoryTest, SharedPathFixtures) {
  base::FilePath source;
  ASSERT_TRUE(base::PathService::Get(base::DIR_SRC_TEST_DATA_ROOT, &source));
  std::string fixtures;
  ASSERT_TRUE(base::ReadFileToString(
      source.Append("chrome/browser/magican/common/private-run-dir.tsv"),
      &fixtures));
  for (const std::string_view row : base::SplitStringPiece(
           fixtures, "\n", base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    if (row.starts_with('#')) {
      continue;
    }
    SCOPED_TRACE(row);
    const auto fields = base::SplitStringPiece(
        row, "\t", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL);
    ASSERT_EQ(fields.size(), 6u);
    const auto optional_input = [&](size_t index)
        -> std::optional<std::string_view> {
      if (fields.at(index) == "-") {
        return std::nullopt;
      }
      return fields.at(index);
    };
    auto result = ResolvePrivateRunDirectory(
        fields.at(0) == "mac", base::FilePath(fields.at(1)), optional_input(2),
        optional_input(3), base::FilePath(optional_input(4).value_or("")));
    if (fields.at(5) == "error") {
      EXPECT_FALSE(result.has_value());
      continue;
    }
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->value(), fields.at(5));
  }
}

TEST(PrivateRunDirectoryTest, SharedCompleteBootstrapDocuments) {
  base::FilePath source;
  ASSERT_TRUE(base::PathService::Get(base::DIR_SRC_TEST_DATA_ROOT, &source));
  std::string fixtures;
  ASSERT_TRUE(base::ReadFileToString(
      source.Append("chrome/browser/magican/common/private-run-bootstrap.tsv"),
      &fixtures));
  for (const auto row : base::SplitStringPiece(
           fixtures, "\n", base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    if (row.starts_with('#')) {
      continue;
    }
    const auto fields = base::SplitStringPiece(row, "\t", base::KEEP_WHITESPACE,
                                               base::SPLIT_WANT_ALL);
    ASSERT_EQ(fields.size(), 3u);
    SCOPED_TRACE(fields[0]);
    const auto document =
        base::JSONReader::Read(fields[2], base::JSON_PARSE_RFC);
    ASSERT_TRUE(document && document->is_string());
    const auto result =
        ParsePrivateRunDirectoryBootstrap(document->GetString());
    if (fields[1] == "error") {
      EXPECT_FALSE(result.has_value());
    } else {
      ASSERT_TRUE(result.has_value());
      if (fields[1] == "absent") {
        EXPECT_FALSE(result->has_value());
      } else {
        ASSERT_TRUE(result->has_value());
        EXPECT_EQ(**result, fields[1]);
      }
    }
  }
}

TEST(PrivateRunDirectoryTest, RefusesLinksAndSharedDirectory) {
  base::ScopedTempDir temporary;
  ASSERT_TRUE(temporary.CreateUniqueTempDir());
  const auto parent = base::MakeAbsoluteFilePath(temporary.GetPath());
  const auto path = parent.Append("run");
  ASSERT_EQ(OpenPrivateRunDirectory(path).error(), RunDirError::kMissing);
  ASSERT_TRUE(OpenPrivateRunDirectory(path, RunDirMode::kCreate).has_value());
  const auto link = parent.Append("link");
  ASSERT_TRUE(base::CreateSymbolicLink(path, link));
  EXPECT_FALSE(OpenPrivateRunDirectory(link).has_value());
  ASSERT_EQ(chmod(path.value().c_str(), 0755), 0);
  EXPECT_FALSE(OpenPrivateRunDirectory(path).has_value());
  EXPECT_FALSE(PrivateRunSocketPath(parent, "../outside").has_value());
}

TEST(PrivateRunDirectoryTest, SettingsAndCredentialShareTheRunDirectory) {
  auto run = ResolvePrivateRunDirectory(
      /*is_mac=*/true, base::FilePath("/Users/test"), std::nullopt,
      std::nullopt, base::FilePath());
  ASSERT_TRUE(run.has_value());
  EXPECT_EQ(PrivateRunSocketPath(*run, "settings.sock").value(),
            run->Append("settings.sock"));
  EXPECT_EQ(PrivateRunSocketPath(*run, "credential.sock").value(),
            run->Append("credential.sock"));
}

}  // namespace
}  // namespace magican
