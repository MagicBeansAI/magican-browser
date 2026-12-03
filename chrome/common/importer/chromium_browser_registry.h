// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_COMMON_IMPORTER_CHROMIUM_BROWSER_REGISTRY_H_
#define CHROME_COMMON_IMPORTER_CHROMIUM_BROWSER_REGISTRY_H_

#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_path.h"

// The Chromium-family browsers Magican can import from (Chrome, Chromium,
// Brave, Edge, Vivaldi, Opera, Arc, and Dia once its paths are confirmed).
// One row per browser: adding a browser is a one-row change in the .cc file.
//
// The registry is pure data. It reads nothing from disk and never touches the
// keychain; discovery (chrome/browser/importer) and the importer
// (chrome/utility/importer) use it to find files.
namespace importer {

// How a browser lays out its profiles inside its user data directory.
enum class ChromiumProfileLayout {
  // `<user data dir>/Local State` lists the profiles, and each profile is a
  // subdirectory ("Default", "Profile 1", ...).
  kStandard,
  // Opera: the default profile is the user data directory itself, and extra
  // profiles live in `<user data dir>/_side_profiles/<name>/`.
  kOperaFlat,
};

struct ChromiumBrowserInfo {
  // Stable identifier. It is part of the import ledger key, so it must never
  // change once shipped.
  std::string_view id;
  // Product name shown to the user and used for the bookmark import folder.
  // Brand names are not localized.
  std::string_view display_name;
  // The user data directory, relative to the import root (on macOS,
  // ~/Library/Application Support). '/'-separated.
  std::string_view user_data_dir;
  // The app's bundle identifier, used to tell whether the browser is running.
  std::string_view bundle_id;
  ChromiumProfileLayout layout;
  // The generic-password item that holds the browser's "Safe Storage"
  // password on macOS. Read-only, and only after the user's consent.
  std::string_view keychain_service;
  std::string_view keychain_account;
  // False until the owner confirms the directory and keychain names on a test
  // machine (design D7). Unconfirmed rows stay hidden unless the caller asks
  // for them (the MagicanImportUnconfirmedBrowsers feature).
  bool paths_confirmed;
};

// Every row, confirmed or not, in display order.
base::span<const ChromiumBrowserInfo> GetAllChromiumBrowsers();

// The rows discovery should look at: the confirmed ones, plus the unconfirmed
// ones when `include_unconfirmed` is true.
std::vector<const ChromiumBrowserInfo*> GetChromiumBrowsers(
    bool include_unconfirmed);

// Looks up a row by `id`, confirmed or not. Returns nullptr for unknown ids.
const ChromiumBrowserInfo* FindChromiumBrowser(std::string_view id);

// `<import_root>/<browser.user_data_dir>`. Empty if `import_root` is empty.
base::FilePath GetChromiumUserDataDir(const base::FilePath& import_root,
                                      const ChromiumBrowserInfo& browser);

// The directory that holds every browser's user data directory. On macOS this
// is ~/Library/Application Support; on other platforms it is empty (Chromium
// import is macOS-only for v1), so discovery finds nothing there.
//
// Tests replace it with ScopedChromiumImportRootOverride, so no test ever
// reads a real profile.
base::FilePath GetDefaultChromiumImportRoot();

// Replaces GetDefaultChromiumImportRoot() for its lifetime. Create it before
// starting discovery and destroy it after discovery finishes: the override is
// read from the discovery worker thread without a lock. Overrides do not nest.
class ScopedChromiumImportRootOverride {
 public:
  explicit ScopedChromiumImportRootOverride(const base::FilePath& root);
  ScopedChromiumImportRootOverride(const ScopedChromiumImportRootOverride&) =
      delete;
  ScopedChromiumImportRootOverride& operator=(
      const ScopedChromiumImportRootOverride&) = delete;
  ~ScopedChromiumImportRootOverride();
};

// The profile directory name used for Opera's root profile, whose files live
// directly in the user data directory. It keeps ledger keys non-empty.
inline constexpr std::string_view kChromiumRootProfileDir = ".";

// Opera's side profiles directory (ChromiumProfileLayout::kOperaFlat).
inline constexpr std::string_view kOperaSideProfilesDir = "_side_profiles";

// The stable key of one source profile: "<browser id>/<profile dir>". It
// marks the profile's bookmark import root and keys its import ledger entry.
// It holds no URL and no user name.
std::string MakeChromiumImportSourceKey(std::string_view browser_id,
                                        std::string_view profile_dir);

}  // namespace importer

#endif  // CHROME_COMMON_IMPORTER_CHROMIUM_BROWSER_REGISTRY_H_
