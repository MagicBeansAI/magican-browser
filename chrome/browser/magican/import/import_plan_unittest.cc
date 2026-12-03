// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/import/import_plan.h"

#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::browser_import {
namespace {

using user_data_importer::SourceProfile;

SourceProfile MakeProfile(std::string dir, uint16_t services) {
  SourceProfile profile;
  profile.importer_type = user_data_importer::TYPE_CHROMIUM;
  profile.importer_name = u"Chrome";
  profile.browser_id = "chrome";
  profile.profile_dir = dir;
  profile.profile = base::UTF8ToUTF16(dir);
  profile.source_path = base::FilePath("/fixture").AppendASCII(dir);
  profile.services_supported = services;
  return profile;
}

std::vector<TargetInfo> Targets() {
  return {
      {.id = "Default",
       .name = "Me",
       .path = base::FilePath("/user/Default"),
       .current = true},
      {.id = "Profile 1",
       .name = "Work",
       .path = base::FilePath("/user/Profile 1")},
  };
}

base::DictValue Mapping(std::string profile_id, base::DictValue target) {
  return base::DictValue()
      .Set("source_profile_id", std::move(profile_id))
      .Set("target", std::move(target));
}

base::DictValue Kind(std::string kind) {
  return base::DictValue().Set("kind", std::move(kind));
}

base::ListValue Items(std::vector<std::string> names) {
  base::ListValue items;
  for (std::string& name : names) {
    items.Append(std::move(name));
  }
  return items;
}

class MagicanImportPlanTest : public testing::Test {
 protected:
  const std::vector<SourceProfile> profiles_ = {
      MakeProfile("Default",
                  user_data_importer::FAVORITES | user_data_importer::HISTORY |
                      user_data_importer::PASSWORDS),
      MakeProfile("Profile 2", user_data_importer::FAVORITES),
  };
  const std::vector<TargetInfo> targets_ = Targets();

  base::expected<ImportPlan, ErrorCode> Build(base::ListValue mappings,
                                              base::ListValue items) {
    base::DictValue request;
    request.Set("source_id", "chromium:chrome");
    request.Set("mappings", std::move(mappings));
    request.Set("items", std::move(items));
    return BuildImportPlan(request, "chromium:chrome", profiles_, targets_,
                           "plan");
  }
};

TEST_F(MagicanImportPlanTest, MapsEachProfileAndIntersectsItems) {
  base::ListValue mappings;
  mappings.Append(Mapping("Default", Kind("current")));
  mappings.Append(
      Mapping("Profile 2", Kind("new").Set("name", "  Chrome Work  ")));
  auto plan = Build(std::move(mappings),
                    Items({"bookmarks", "passwords", "reading_list"}));
  ASSERT_TRUE(plan.has_value());
  ASSERT_EQ(plan->runs.size(), 2u);
  EXPECT_EQ(plan->runs[0].run_id, "r1");
  EXPECT_EQ(plan->runs[0].target_kind, TargetKind::kCurrent);
  EXPECT_EQ(plan->runs[0].target_path, base::FilePath("/user/Default"));
  EXPECT_EQ(plan->runs[0].items,
            user_data_importer::FAVORITES | user_data_importer::PASSWORDS);
  EXPECT_EQ(plan->runs[1].target_kind, TargetKind::kNew);
  EXPECT_EQ(plan->runs[1].target_name, "Chrome Work");
  EXPECT_EQ(plan->runs[1].items, user_data_importer::FAVORITES);
  EXPECT_TRUE(plan->ImportsPasswords());
  EXPECT_EQ(plan->NewProfileNames(), std::vector<std::string>{"Chrome Work"});

  base::DictValue value = plan->ToValue();
  EXPECT_EQ(value.FindInt("keychain_reads"), 1);
  EXPECT_EQ(value.FindBool("passwords_sync_enabled"), false);
  const base::ListValue* files = value.FindList("files");
  ASSERT_TRUE(files);
  for (const base::Value& file : *files) {
    EXPECT_EQ(file.GetString().find_first_of("/\\"), std::string::npos);
  }
}

TEST_F(MagicanImportPlanTest, SafariZipOffersReadingListWithoutKeychain) {
  auto source = MakeProfile(
      "zip", user_data_importer::READING_LIST | user_data_importer::PASSWORDS);
  source.importer_type = user_data_importer::TYPE_UNKNOWN;
  source.browser_id = "safari-zip";
  source.importer_name = u"Safari export";
  std::vector<SourceProfile> profiles = {source};
  base::ListValue mappings;
  mappings.Append(Mapping("zip", Kind("current")));
  const auto plan = BuildImportPlan(
      base::DictValue()
          .Set("mappings", std::move(mappings))
          .Set("items", Items({"passwords", "reading_list", "autofill"})),
      "file:fixture", profiles, targets_, "plan");
  ASSERT_TRUE(plan.has_value());
  EXPECT_EQ(plan->runs[0].items,
            user_data_importer::READING_LIST | user_data_importer::PASSWORDS);
  EXPECT_EQ(plan->ToValue().FindInt("keychain_reads"), 0);
}

TEST_F(MagicanImportPlanTest, ExistingCurrentIdIsCurrent) {
  base::ListValue mappings;
  mappings.Append(
      Mapping("Default", Kind("existing").Set("profile_id", "Default")));
  mappings.Append(Mapping("Profile 2", Kind("skip")));
  auto plan = Build(std::move(mappings), Items({"bookmarks"}));
  ASSERT_TRUE(plan.has_value());
  ASSERT_EQ(plan->runs.size(), 1u);
  EXPECT_EQ(plan->runs[0].target_kind, TargetKind::kCurrent);
  EXPECT_EQ(plan->ToValue().FindInt("keychain_reads"), 0);
}

TEST_F(MagicanImportPlanTest, RejectsBadMappings) {
  // A profile left out.
  {
    base::ListValue mappings;
    mappings.Append(Mapping("Default", Kind("current")));
    EXPECT_EQ(Build(std::move(mappings), Items({"bookmarks"})).error(),
              ErrorCode::kBadArguments);
  }
  // Mapped twice.
  {
    base::ListValue mappings;
    mappings.Append(Mapping("Default", Kind("current")));
    mappings.Append(Mapping("Default", Kind("skip")));
    EXPECT_FALSE(Build(std::move(mappings), Items({"bookmarks"})).has_value());
  }
  // An id discovery did not find (never a path).
  {
    base::ListValue mappings;
    mappings.Append(Mapping("Default", Kind("current")));
    mappings.Append(Mapping("/Users/x/Library", Kind("skip")));
    EXPECT_FALSE(Build(std::move(mappings), Items({"bookmarks"})).has_value());
  }
  // Everything skipped.
  {
    base::ListValue mappings;
    mappings.Append(Mapping("Default", Kind("skip")));
    mappings.Append(Mapping("Profile 2", Kind("skip")));
    EXPECT_FALSE(Build(std::move(mappings), Items({"bookmarks"})).has_value());
  }
  // Unknown existing profile, empty new name.
  {
    base::ListValue mappings;
    mappings.Append(
        Mapping("Default", Kind("existing").Set("profile_id", "Nope")));
    mappings.Append(Mapping("Profile 2", Kind("new").Set("name", "   ")));
    EXPECT_FALSE(Build(std::move(mappings), Items({"bookmarks"})).has_value());
  }
  // Nothing left after intersecting the items.
  {
    base::ListValue mappings;
    mappings.Append(Mapping("Default", Kind("skip")));
    mappings.Append(Mapping("Profile 2", Kind("current")));
    EXPECT_FALSE(Build(std::move(mappings), Items({"history"})).has_value());
  }
}

}  // namespace
}  // namespace magican::browser_import
