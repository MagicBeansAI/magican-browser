// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/snapshot_structure.h"

#include <utility>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::automation {
namespace {

base::Value SnapshotReply(base::ListValue roles) {
  return base::Value(
      base::DictValue().Set("roles", std::move(roles)).Set("truncated", false));
}

TEST(SnapshotStructureTest, ReturnsTheVersionedRoleVocabulary) {
  auto snapshot = DecodeSnapshotStructure(
      SnapshotReply(base::ListValue().Append("main").Append("heading")));
  ASSERT_TRUE(snapshot);
  EXPECT_EQ(1, snapshot->FindInt("version"));
  ASSERT_TRUE(snapshot->FindList("roles"));
  EXPECT_EQ(2u, snapshot->FindList("roles")->size());
  EXPECT_EQ(false, snapshot->FindBool("truncated"));
}

TEST(SnapshotStructureTest, RefusesUnrecognizedFieldsOrRoles) {
  auto with_text = SnapshotReply(base::ListValue().Append("button"));
  with_text.GetDict().Set("text", "Synthetic private content");
  EXPECT_FALSE(DecodeSnapshotStructure(std::move(with_text)));
  EXPECT_FALSE(DecodeSnapshotStructure(
      SnapshotReply(base::ListValue().Append("password"))));
  EXPECT_FALSE(DecodeSnapshotStructure(
      SnapshotReply(base::ListValue().Append(base::DictValue()))));
}

TEST(SnapshotStructureTest, RefusesAnOversizedRoleList) {
  base::ListValue roles;
  for (int i = 0; i < 129; ++i) {
    roles.Append("heading");
  }
  EXPECT_FALSE(DecodeSnapshotStructure(SnapshotReply(std::move(roles))));
}

}  // namespace
}  // namespace magican::automation
