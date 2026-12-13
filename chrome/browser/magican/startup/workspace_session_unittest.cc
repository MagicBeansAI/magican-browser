// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/workspace_session.h"

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::startup {
namespace {

WorkspaceRoster MigrationRoster() {
  WorkspaceRoster roster;
  roster.rows = {
      {"own", "Own", "set-own", 1, "generation-own"},
      {"shared", "Shared", "set-shared", 2, "generation-shared"},
  };
  return roster;
}

std::string Confirmation() {
  return base::WriteJson(base::DictValue()
                             .Set("expected_source_generation", "generation-own")
                             .Set("expected_source_set", "set-own")
                             .Set("expected_destination_generation", "generation-shared")
                             .Set("expected_destination_set", "set-shared")
                             .Set("confirm_retire_own_set", true))
      .value();
}

TEST(WorkspaceSignInMigrationTest, ExactSnapshotsMatch) {
  EXPECT_TRUE(WorkspaceSignInConfirmationMatchesRows(
      MigrationRoster(), "own", "shared", Confirmation()));
}

TEST(WorkspaceSignInMigrationTest, DestinationSetDriftIsRefused) {
  auto body = base::JSONReader::ReadDict(Confirmation(), base::JSON_PARSE_RFC);
  body->Set("expected_destination_set", "another-set");
  EXPECT_FALSE(WorkspaceSignInConfirmationMatchesRows(
      MigrationRoster(), "own", "shared", base::WriteJson(*body).value()));
}

TEST(WorkspaceSignInMigrationTest, ExplicitConfirmationIsRequired) {
  auto body = base::JSONReader::ReadDict(Confirmation(), base::JSON_PARSE_RFC);
  body->Set("confirm_retire_own_set", false);
  EXPECT_FALSE(WorkspaceSignInConfirmationMatchesRows(
      MigrationRoster(), "own", "shared", base::WriteJson(*body).value()));
}

}  // namespace
}  // namespace magican::startup
