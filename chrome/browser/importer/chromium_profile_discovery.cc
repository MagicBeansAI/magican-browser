// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_profile_discovery.h"

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <set>
#include <utility>

#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/values.h"
#include "chrome/common/importer/chromium_browser_registry.h"

namespace importer {

BASE_FEATURE(kMagicanImportUnconfirmedBrowsers,
             base::FEATURE_DISABLED_BY_DEFAULT);

namespace {

// Local State is small; anything larger is not a real one.
constexpr size_t kMaxLocalStateBytes = 16 * 1024 * 1024;

// The importer's cap for Preferences (chromium_importer.cc).
constexpr size_t kMaxPreferencesBytes = 32 * 1024 * 1024;

// Directories Chromium keeps next to real profiles that are never imported.
constexpr std::string_view kNonProfileDirs[] = {"Guest Profile",
                                                "System Profile"};

bool AnyFileExists(const base::FilePath& dir,
                   std::initializer_list<std::string_view> names) {
  for (std::string_view name : names) {
    if (base::PathExists(dir.AppendASCII(name))) {
      return true;
    }
  }
  return false;
}

// A profile directory name from Local State must be a single, plain path
// component: the file may be stale or hand-edited.
bool IsSafeProfileDirName(std::string_view dir) {
  if (dir.empty() || dir == "." || dir == ".." || !base::IsStringASCII(dir) ||
      dir.find_first_of("/\\") != std::string_view::npos) {
    return false;
  }
  return std::ranges::find(kNonProfileDirs, dir) == std::end(kNonProfileDirs);
}

std::optional<base::DictValue> ReadLocalState(
    const base::FilePath& user_data_dir) {
  std::string contents;
  if (!base::ReadFileToStringWithMaxSize(
          user_data_dir.AppendASCII("Local State"), &contents,
          kMaxLocalStateBytes)) {
    return std::nullopt;
  }
  return base::JSONReader::ReadDict(contents, base::JSON_PARSE_RFC);
}

// Builds a SourceProfile for `profile_path`, or nullopt if nothing in it can
// be imported.
std::optional<user_data_importer::SourceProfile> MakeSourceProfile(
    const ChromiumBrowserInfo& browser,
    const base::FilePath& profile_path,
    std::string_view profile_dir,
    std::u16string profile_name,
    std::u16string account_label) {
  if (!base::DirectoryExists(profile_path)) {
    return std::nullopt;
  }
  const uint16_t services = GetChromiumProfileServices(profile_path);
  if (services == user_data_importer::NONE) {
    return std::nullopt;
  }
  user_data_importer::SourceProfile profile;
  profile.importer_name = base::UTF8ToUTF16(browser.display_name);
  profile.importer_type = user_data_importer::TYPE_CHROMIUM;
  profile.source_path = profile_path;
  profile.services_supported = services;
  profile.profile = std::move(profile_name);
  profile.browser_id = std::string(browser.id);
  profile.profile_dir = std::string(profile_dir);
  profile.account_label = std::move(account_label);
  return profile;
}

struct InfoCacheEntry {
  std::u16string name;
  std::u16string user_name;
  bool skip = false;
};

InfoCacheEntry ParseInfoCacheEntry(const base::DictValue& entry) {
  InfoCacheEntry result;
  if (const std::string* name = entry.FindString("name")) {
    result.name = base::UTF8ToUTF16(*name);
  }
  if (const std::string* user_name = entry.FindString("user_name")) {
    result.user_name = base::UTF8ToUTF16(*user_name);
  }
  // Chromium persists supervision as a non-empty "managed_user_id"
  // (ProfileAttributesEntry::kSupervisedUserId). "supervised_user_id" is
  // checked too, in case a fork writes that name.
  bool supervised = false;
  for (const char* key : {"managed_user_id", "supervised_user_id"}) {
    const std::string* id = entry.FindString(key);
    supervised |= id && !id->empty();
  }
  result.skip = entry.FindBool("is_ephemeral").value_or(false) || supervised;
  return result;
}

std::vector<user_data_importer::SourceProfile> DetectStandardProfiles(
    const ChromiumBrowserInfo& browser,
    const base::FilePath& user_data_dir) {
  std::vector<user_data_importer::SourceProfile> profiles;
  std::optional<base::DictValue> local_state = ReadLocalState(user_data_dir);
  const base::DictValue* profile_dict =
      local_state ? local_state->FindDict("profile") : nullptr;
  const base::DictValue* info_cache =
      profile_dict ? profile_dict->FindDict("info_cache") : nullptr;

  if (!info_cache) {
    // No usable Local State: offer the default profile if it is there.
    std::optional<user_data_importer::SourceProfile> profile =
        MakeSourceProfile(browser, user_data_dir.AppendASCII("Default"),
                          "Default", base::UTF8ToUTF16(browser.display_name),
                          std::u16string());
    if (profile) {
      profile->last_used = true;
      profiles.push_back(std::move(*profile));
    }
    return profiles;
  }

  // Order: profiles_order first, then the rest by directory name.
  std::vector<std::string> order;
  std::set<std::string> seen;
  if (const base::ListValue* profiles_order =
          profile_dict->FindList("profiles_order")) {
    for (const base::Value& dir : *profiles_order) {
      if (dir.is_string() && info_cache->contains(dir.GetString()) &&
          seen.insert(dir.GetString()).second) {
        order.push_back(dir.GetString());
      }
    }
  }
  std::vector<std::string> rest;
  for (const auto [dir, unused] : *info_cache) {
    if (!seen.contains(dir)) {
      rest.push_back(dir);
    }
  }
  std::ranges::sort(rest);
  order.insert(order.end(), rest.begin(), rest.end());

  const std::string* last_used = profile_dict->FindString("last_used");
  for (const std::string& dir : order) {
    const base::DictValue* entry = info_cache->FindDict(dir);
    if (!entry || !IsSafeProfileDirName(dir)) {
      continue;
    }
    InfoCacheEntry parsed = ParseInfoCacheEntry(*entry);
    if (parsed.skip) {
      continue;
    }
    std::optional<user_data_importer::SourceProfile> profile =
        MakeSourceProfile(browser, user_data_dir.AppendASCII(dir), dir,
                          std::move(parsed.name), std::move(parsed.user_name));
    if (!profile) {
      continue;
    }
    profile->last_used = last_used && *last_used == dir;
    profiles.push_back(std::move(*profile));
  }

  // The last-used profile goes first: it maps to the current Magican profile
  // by default (design, section 3).
  std::ranges::stable_partition(
      profiles, [](const user_data_importer::SourceProfile& profile) {
        return profile.last_used;
      });
  return profiles;
}

std::vector<user_data_importer::SourceProfile> DetectOperaProfiles(
    const ChromiumBrowserInfo& browser,
    const base::FilePath& user_data_dir) {
  std::vector<user_data_importer::SourceProfile> profiles;
  std::optional<user_data_importer::SourceProfile> root = MakeSourceProfile(
      browser, user_data_dir, kChromiumRootProfileDir,
      base::UTF8ToUTF16(browser.display_name), std::u16string());
  if (root) {
    root->last_used = true;
    profiles.push_back(std::move(*root));
  }

  const base::FilePath side_dir =
      user_data_dir.AppendASCII(kOperaSideProfilesDir);
  std::vector<base::FilePath> side_profiles;
  base::FileEnumerator enumerator(side_dir, /*recursive=*/false,
                                  base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = enumerator.Next(); !path.empty();
       path = enumerator.Next()) {
    side_profiles.push_back(path);
  }
  std::ranges::sort(side_profiles);
  for (const base::FilePath& path : side_profiles) {
    const std::string name = path.BaseName().MaybeAsASCII();
    if (!IsSafeProfileDirName(name)) {
      continue;
    }
    std::optional<user_data_importer::SourceProfile> profile =
        MakeSourceProfile(browser, path,
                          std::string(kOperaSideProfilesDir) + "/" + name,
                          base::UTF8ToUTF16(name), std::u16string());
    if (profile) {
      profiles.push_back(std::move(*profile));
    }
  }
  return profiles;
}

}  // namespace

uint16_t GetChromiumProfileServices(const base::FilePath& profile_path) {
  uint16_t services = user_data_importer::NONE;
  if (AnyFileExists(profile_path, {"Bookmarks", "AccountBookmarks"})) {
    services |= user_data_importer::FAVORITES;
  }
  if (AnyFileExists(profile_path, {"History"})) {
    services |= user_data_importer::HISTORY;
  }
  if (AnyFileExists(profile_path, {"Web Data"})) {
    services |= user_data_importer::SEARCH_ENGINES |
                user_data_importer::AUTOFILL_FORM_DATA;
  }
  if (AnyFileExists(profile_path, {"Preferences"})) {
    services |= user_data_importer::HOME_PAGE;
  }
#if BUILDFLAG(IS_MAC)
  if (AnyFileExists(profile_path, {"Login Data", "Login Data For Account"})) {
    services |= user_data_importer::PASSWORDS;
  }
#endif
  return services;
}

std::vector<user_data_importer::SourceProfile> DetectChromiumBrowserProfiles(
    const ChromiumBrowserInfo& browser,
    const base::FilePath& user_data_dir) {
  base::ScopedBlockingCall scoped_blocking_call(FROM_HERE,
                                                base::BlockingType::MAY_BLOCK);
  if (user_data_dir.empty() || !base::DirectoryExists(user_data_dir)) {
    return {};
  }
  switch (browser.layout) {
    case ChromiumProfileLayout::kStandard:
      return DetectStandardProfiles(browser, user_data_dir);
    case ChromiumProfileLayout::kOperaFlat:
      return DetectOperaProfiles(browser, user_data_dir);
  }
  return {};
}

std::vector<user_data_importer::SourceProfile> DetectChromiumProfiles(
    const base::FilePath& import_root,
    bool include_unconfirmed,
    std::string_view default_browser_bundle_id,
    const IsBundleRunningCallback& is_running) {
  std::vector<user_data_importer::SourceProfile> profiles;
  if (import_root.empty()) {
    return profiles;
  }
  std::vector<const ChromiumBrowserInfo*> browsers =
      GetChromiumBrowsers(include_unconfirmed);
  std::ranges::stable_partition(
      browsers,
      [default_browser_bundle_id](const ChromiumBrowserInfo* browser) {
        return !default_browser_bundle_id.empty() &&
               base::EqualsCaseInsensitiveASCII(browser->bundle_id,
                                                default_browser_bundle_id);
      });

  for (const ChromiumBrowserInfo* browser : browsers) {
    std::vector<user_data_importer::SourceProfile> browser_profiles =
        DetectChromiumBrowserProfiles(
            *browser, GetChromiumUserDataDir(import_root, *browser));
    if (browser_profiles.empty()) {
      continue;
    }
    const bool running = is_running && is_running.Run(browser->bundle_id);
    for (user_data_importer::SourceProfile& profile : browser_profiles) {
      profile.source_running = running;
      profiles.push_back(std::move(profile));
    }
  }
  return profiles;
}

std::optional<GURL> ReadChromiumProfileHomePage(
    const base::FilePath& profile_path) {
  base::ScopedBlockingCall scoped_blocking_call(FROM_HERE,
                                                base::BlockingType::MAY_BLOCK);
  // Preferences is a JSON file Chromium replaces atomically, so reading the
  // live file is safe (unlike the SQLite databases, which are only ever read
  // from a private copy).
  std::string contents;
  if (profile_path.empty() || !base::ReadFileToStringWithMaxSize(
                                  profile_path.AppendASCII("Preferences"),
                                  &contents, kMaxPreferencesBytes)) {
    return std::nullopt;
  }
  std::optional<base::DictValue> prefs =
      base::JSONReader::ReadDict(contents, base::JSON_PARSE_RFC);
  // Same rules as ChromiumImporter::ImportHomePage().
  if (!prefs || prefs->FindBool("homepage_is_newtabpage").value_or(true)) {
    return std::nullopt;
  }
  const std::string* homepage = prefs->FindString("homepage");
  if (!homepage) {
    return std::nullopt;
  }
  GURL url(*homepage);
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
    return std::nullopt;
  }
  return url;
}

const ChromiumBrowserInfo* FindChromiumBrowserByBundleId(
    std::string_view bundle_id) {
  if (bundle_id.empty()) {
    return nullptr;
  }
  for (const ChromiumBrowserInfo& browser : GetAllChromiumBrowsers()) {
    if (base::EqualsCaseInsensitiveASCII(browser.bundle_id, bundle_id)) {
      return &browser;
    }
  }
  return nullptr;
}

}  // namespace importer
