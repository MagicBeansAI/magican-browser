// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_PLAN_H_
#define CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_PLAN_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/import/import_types.h"
#include "components/user_data_importer/common/importer_data_types.h"

namespace magican::browser_import {

// A Magican profile the page may import into (TargetProfile, A.3).
struct TargetInfo {
  // Opaque to the page: the profile directory's base name.
  std::string id;
  std::string name;
  base::FilePath path;
  bool current = false;
};

// One (source profile, target profile) import of a plan (PlanRun, A.3).
struct PlannedRun {
  PlannedRun();
  PlannedRun(const PlannedRun&);
  PlannedRun& operator=(const PlannedRun&);
  PlannedRun(PlannedRun&&);
  PlannedRun& operator=(PlannedRun&&);
  ~PlannedRun();

  std::string run_id;
  // Copied from browser-side discovery, picked by its id: never built from
  // anything the page sent (Fable r2, N2).
  user_data_importer::SourceProfile source;
  TargetKind target_kind = TargetKind::kCurrent;
  // kCurrent and kExisting: the target's directory, from the profile
  // attributes storage.
  base::FilePath target_path;
  // The target's display name; for kNew, the name of the profile to create.
  std::string target_name;
  // ImportItem bits: the page's choice intersected with what the source
  // profile supplies.
  uint16_t items = 0;
  // The source's custom http(s) home page, shown on the plan screen before
  // it is imported (only when `items` has HOME_PAGE, the source has one, and
  // it holds no user name or password).
  std::optional<std::string> home_page_url;
};

// The page's current plan (ImportPlan, A.3). One source per plan (A.10).
struct ImportPlan {
  ImportPlan();
  ImportPlan(const ImportPlan&);
  ImportPlan& operator=(const ImportPlan&);
  ImportPlan(ImportPlan&&);
  ImportPlan& operator=(ImportPlan&&);
  ~ImportPlan();

  std::string plan_id;
  std::string source_id;
  std::string browser_id;
  std::string source_name;
  // The source browser's Safe Storage item name, e.g. "Chrome Safe Storage".
  std::string keychain_item;
  // In run order: the source's profile order.
  std::vector<PlannedRun> runs;
  bool source_running = false;
  // Derived from the exact target profiles on the browser UI thread.
  bool passwords_sync_enabled = false;
  // Magican is not the default browser yet (summary `next`).
  bool offer_default_browser = false;

  bool ImportsPasswords() const;
  // Distinct names of the profiles to create, in run order.
  std::vector<std::string> NewProfileNames() const;
  base::DictValue ToValue() const;
};

// The longest profile name the page may ask for, in UTF-16 code units.
inline constexpr size_t kMaxNewProfileNameLength = 100;

// Validates an import_get_plan request (A.4) against browser-side state and
// builds the plan, without the parts that need file reads
// (`source_running`, `home_page_url`, `offer_default_browser`).
//
// `source_profiles` are the discovered profiles of the request's source, in
// order. Every one must be mapped exactly once; at least one mapping must
// import something; an `existing` id must be one of `targets`; a `new` name
// must not be empty after trimming. Items are intersected per profile, and a
// run with no item left is dropped. Errors: kBadArguments.
base::expected<ImportPlan, ErrorCode> BuildImportPlan(
    const base::DictValue& request,
    const std::string& source_id,
    base::span<const user_data_importer::SourceProfile> source_profiles,
    base::span<const TargetInfo> targets,
    std::string plan_id);

// The source profile ids the page sees (SourceProfileInfo.id): the profile
// directory name, which is unique within its browser and stable across
// discovery runs.
std::string SourceProfileId(const user_data_importer::SourceProfile& profile);

}  // namespace magican::browser_import

#endif  // CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_PLAN_H_
