// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_IMPORTER_CHROMIUM_PROFILE_DISCOVERY_H_
#define CHROME_BROWSER_IMPORTER_CHROMIUM_PROFILE_DISCOVERY_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/feature_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "build/build_config.h"
#include "components/user_data_importer/common/importer_data_types.h"
#include "url/gurl.h"

namespace importer {

struct ChromiumBrowserInfo;

// Shows registry rows whose paths are not confirmed yet (Dia, Opera GX).
// Off by default (design D7).
BASE_DECLARE_FEATURE(kMagicanImportUnconfirmedBrowsers);

// Returns the ImportItem bits a Chromium-family profile directory can supply,
// judged by which files exist. PASSWORDS is offered only on macOS, where the
// Safe Storage key can be read from the keychain.
uint16_t GetChromiumProfileServices(const base::FilePath& profile_path);

// Finds the profiles of one browser in `user_data_dir`. File reads only: no
// keychain access, no prompts. Runs on a blocking-capable thread.
//
// Standard layout: profiles come from `Local State`'s `profile.info_cache`.
// Ephemeral and supervised profiles, directories that don't exist and
// directories with nothing importable are skipped. Profiles follow
// `profile.profiles_order`, with `profile.last_used` first. If `Local State`
// is missing or unreadable, a `Default` directory is still offered.
//
// Opera layout: the root profile, then each `_side_profiles/<name>`.
std::vector<user_data_importer::SourceProfile> DetectChromiumBrowserProfiles(
    const ChromiumBrowserInfo& browser,
    const base::FilePath& user_data_dir);

using IsBundleRunningCallback =
    base::RepeatingCallback<bool(std::string_view bundle_id)>;

// Finds the profiles of every registry browser under `import_root`. The
// magican://import page calls this directly; ImporterList (the stock
// importData dialog and first-run import) never offers Chromium sources,
// since it has no consent step and no per-item failure reporting.
// The
// default browser (matched by `default_browser_bundle_id`) comes first; the
// others keep registry order. `is_running` sets
// SourceProfile::source_running; it may be null.
std::vector<user_data_importer::SourceProfile> DetectChromiumProfiles(
    const base::FilePath& import_root,
    bool include_unconfirmed,
    std::string_view default_browser_bundle_id,
    const IsBundleRunningCallback& is_running);

// The custom home page `profile_path`'s Preferences select, read the same way
// the importer does (HOME_PAGE): nullopt when the profile uses the New Tab
// page, has no home page, or it is not http(s). File reads only. For the
// magican://import plan, so the user sees the page before it is imported (a
// hijacked home page must not carry over silently).
std::optional<GURL> ReadChromiumProfileHomePage(
    const base::FilePath& profile_path);

// The registry row whose bundle id matches `bundle_id` (case-insensitive),
// confirmed or not; nullptr if none.
const ChromiumBrowserInfo* FindChromiumBrowserByBundleId(
    std::string_view bundle_id);

#if BUILDFLAG(IS_MAC)
// The bundle id of the app that opens http URLs, or "" if unknown.
std::string GetDefaultBrowserBundleId();

// True if an app with `bundle_id` is running for this user.
bool IsBundleRunning(std::string_view bundle_id);
#endif

}  // namespace importer

#endif  // CHROME_BROWSER_IMPORTER_CHROMIUM_PROFILE_DISCOVERY_H_
