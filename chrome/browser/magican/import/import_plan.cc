// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/import/import_plan.h"

#include <map>
#include <set>
#include <string_view>
#include <utility>

#include "base/memory/raw_ptr.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"

namespace magican::browser_import {

namespace {

using user_data_importer::ImportItem;
using user_data_importer::SourceProfile;

// The fixed file names each item copies from a profile directory (A.4
// `files`). Names only, never a path.
struct ItemFiles {
  ImportItem item;
  std::string_view files[3];
};

constexpr ItemFiles kItemFiles[] = {
    {user_data_importer::FAVORITES,
     {"Bookmarks", "AccountBookmarks", "Favicons"}},
    {user_data_importer::HISTORY, {"History"}},
    {user_data_importer::PASSWORDS, {"Login Data", "Login Data For Account"}},
    {user_data_importer::SEARCH_ENGINES, {"Web Data"}},
    {user_data_importer::AUTOFILL_FORM_DATA, {"Web Data"}},
    {user_data_importer::HOME_PAGE, {"Preferences"}},
};

struct Mapping {
  TargetKind kind = TargetKind::kSkip;
  raw_ptr<const TargetInfo> target = nullptr;
  std::string new_name;
};

// Parses one mapping's target. nullopt for anything malformed.
std::optional<Mapping> ParseTarget(const base::DictValue& target,
                                   base::span<const TargetInfo> targets) {
  const std::string* kind_name = target.FindString("kind");
  std::optional<TargetKind> kind =
      kind_name ? TargetKindFromName(*kind_name) : std::nullopt;
  if (!kind) {
    return std::nullopt;
  }
  Mapping mapping;
  mapping.kind = *kind;
  switch (*kind) {
    case TargetKind::kSkip:
      return mapping;
    case TargetKind::kCurrent:
    case TargetKind::kExisting: {
      const std::string* id = *kind == TargetKind::kExisting
                                  ? target.FindString("profile_id")
                                  : nullptr;
      if (*kind == TargetKind::kExisting && !id) {
        return std::nullopt;
      }
      for (const TargetInfo& candidate : targets) {
        if (id ? candidate.id == *id : candidate.current) {
          mapping.target = &candidate;
          break;
        }
      }
      if (!mapping.target) {
        return std::nullopt;
      }
      // "Existing" naming the page's own profile is the current profile.
      if (mapping.target->current) {
        mapping.kind = TargetKind::kCurrent;
      }
      return mapping;
    }
    case TargetKind::kNew: {
      const std::string* name = target.FindString("name");
      if (!name) {
        return std::nullopt;
      }
      std::u16string trimmed;
      base::TrimWhitespace(base::UTF8ToUTF16(*name), base::TRIM_ALL, &trimmed);
      if (trimmed.empty() || trimmed.size() > kMaxNewProfileNameLength) {
        return std::nullopt;
      }
      mapping.new_name = base::UTF16ToUTF8(trimmed);
      return mapping;
    }
  }
  return std::nullopt;
}

}  // namespace

PlannedRun::PlannedRun() = default;
PlannedRun::PlannedRun(const PlannedRun&) = default;
PlannedRun& PlannedRun::operator=(const PlannedRun&) = default;
PlannedRun::PlannedRun(PlannedRun&&) = default;
PlannedRun& PlannedRun::operator=(PlannedRun&&) = default;
PlannedRun::~PlannedRun() = default;

ImportPlan::ImportPlan() = default;
ImportPlan::ImportPlan(const ImportPlan&) = default;
ImportPlan& ImportPlan::operator=(const ImportPlan&) = default;
ImportPlan::ImportPlan(ImportPlan&&) = default;
ImportPlan& ImportPlan::operator=(ImportPlan&&) = default;
ImportPlan::~ImportPlan() = default;

bool ImportPlan::ImportsPasswords() const {
  for (const PlannedRun& run : runs) {
    if (run.items & user_data_importer::PASSWORDS) {
      return true;
    }
  }
  return false;
}

std::vector<std::string> ImportPlan::NewProfileNames() const {
  std::vector<std::string> names;
  std::set<std::string> seen;
  for (const PlannedRun& run : runs) {
    if (run.target_kind == TargetKind::kNew &&
        seen.insert(run.target_name).second) {
      names.push_back(run.target_name);
    }
  }
  return names;
}

base::DictValue ImportPlan::ToValue() const {
  uint16_t all_items = 0;
  base::ListValue runs_value;
  for (const PlannedRun& run : runs) {
    all_items |= run.items;
    base::DictValue run_value;
    run_value.Set("run_id", run.run_id);
    run_value.Set("source_profile_id", SourceProfileId(run.source));
    run_value.Set("source_profile_name", base::UTF16ToUTF8(run.source.profile));
    run_value.Set("target_kind", TargetKindName(run.target_kind));
    run_value.Set("target_name", run.target_name);
    run_value.Set("items", ItemsToList(run.items));
    if (run.home_page_url) {
      run_value.Set("home_page_url", *run.home_page_url);
    } else {
      run_value.Set("home_page_url", base::Value());
    }
    runs_value.Append(std::move(run_value));
  }

  base::ListValue files;
  std::set<std::string_view> seen_files;
  if (browser_id == "safari-zip") {
    files.Append("Safari export ZIP");
  } else if (browser_id == "safari") {
    if (all_items & user_data_importer::FAVORITES) {
      files.Append("Bookmarks.plist");
    }
    if (all_items & user_data_importer::HISTORY) {
      files.Append("History.db");
    }
  } else if (browser_id == "bookmarks-html") {
    files.Append("Bookmarks HTML");
  } else {
    for (const ItemFiles& entry : kItemFiles) {
      if (!(all_items & entry.item)) {
        continue;
      }
      for (std::string_view file : entry.files) {
        if (!file.empty() && seen_files.insert(file).second) {
          files.Append(file);
        }
      }
    }
  }

  base::ListValue new_profiles;
  for (const std::string& name : NewProfileNames()) {
    new_profiles.Append(name);
  }

  const bool passwords = ImportsPasswords();
  base::DictValue value;
  value.Set("plan_id", plan_id);
  value.Set("source_id", source_id);
  value.Set("source_name", source_name);
  value.Set("runs", std::move(runs_value));
  value.Set("files", std::move(files));
  value.Set("new_profiles", std::move(new_profiles));
  // Reads, not prompts: one Safe Storage read per browser for the whole
  // import, and macOS decides whether it asks (X1 r1, I-4).
  value.Set("keychain_reads", passwords && browser_id != "safari-zip" ? 1 : 0);
  if (passwords && !keychain_item.empty()) {
    value.Set("keychain_item", keychain_item);
  } else {
    value.Set("keychain_item", base::Value());
  }
  value.Set("source_running", source_running);
  value.Set("imports_passwords", passwords);
  // C1 ruling on M10: imported passwords stay on this Mac until Magican
  // profile sync with passwords (F3/F6) lands; then this reports it.
  value.Set("passwords_sync_enabled", passwords_sync_enabled);
  return value;
}

std::string SourceProfileId(const SourceProfile& profile) {
  return profile.profile_dir;
}

base::expected<ImportPlan, ErrorCode> BuildImportPlan(
    const base::DictValue& request,
    const std::string& source_id,
    base::span<const SourceProfile> source_profiles,
    base::span<const TargetInfo> targets,
    std::string plan_id) {
  const base::ListValue* mappings = request.FindList("mappings");
  const base::ListValue* items = request.FindList("items");
  if (!mappings || !items || source_profiles.empty()) {
    return base::unexpected(ErrorCode::kBadArguments);
  }

  // The page's item choice, for every mapped profile (A.10). Names this
  // source can't supply yet (reading_list, ...) are ignored; anything that
  // is not a string is malformed.
  uint16_t wanted = 0;
  for (const base::Value& item : *items) {
    if (!item.is_string()) {
      return base::unexpected(ErrorCode::kBadArguments);
    }
    if (std::optional<ImportItem> bit = ItemFromName(item.GetString())) {
      wanted |= *bit;
    }
  }

  // Every source profile exactly once, by its id: the page picks among the
  // profiles discovery found and never names a path.
  std::map<std::string, Mapping> by_profile;
  for (const base::Value& entry : *mappings) {
    const base::DictValue* dict = entry.GetIfDict();
    const std::string* profile_id =
        dict ? dict->FindString("source_profile_id") : nullptr;
    const base::DictValue* target = dict ? dict->FindDict("target") : nullptr;
    if (!profile_id || !target) {
      return base::unexpected(ErrorCode::kBadArguments);
    }
    std::optional<Mapping> mapping = ParseTarget(*target, targets);
    if (!mapping) {
      return base::unexpected(ErrorCode::kBadArguments);
    }
    if (!by_profile.emplace(*profile_id, std::move(*mapping)).second) {
      return base::unexpected(ErrorCode::kBadArguments);
    }
  }
  if (by_profile.size() != source_profiles.size()) {
    return base::unexpected(ErrorCode::kBadArguments);
  }

  ImportPlan plan;
  plan.plan_id = std::move(plan_id);
  plan.source_id = source_id;
  plan.browser_id = source_profiles.front().browser_id;
  plan.source_name = base::UTF16ToUTF8(source_profiles.front().importer_name);
  bool any_mapped = false;
  for (const SourceProfile& profile : source_profiles) {
    auto it = by_profile.find(SourceProfileId(profile));
    if (it == by_profile.end()) {
      return base::unexpected(ErrorCode::kBadArguments);
    }
    const Mapping& mapping = it->second;
    if (mapping.kind == TargetKind::kSkip) {
      continue;
    }
    any_mapped = true;
    const uint16_t run_items = wanted & profile.services_supported;
    if (!run_items) {
      continue;
    }
    PlannedRun run;
    run.run_id =
        base::StrCat({"r", base::NumberToString(plan.runs.size() + 1)});
    run.source = profile;
    run.target_kind = mapping.kind;
    run.items = run_items;
    if (mapping.target) {
      run.target_path = mapping.target->path;
      run.target_name = mapping.target->name;
    } else {
      run.target_name = mapping.new_name;
    }
    plan.runs.push_back(std::move(run));
  }
  if (!any_mapped || plan.runs.empty()) {
    return base::unexpected(ErrorCode::kBadArguments);
  }
  return plan;
}

}  // namespace magican::browser_import
