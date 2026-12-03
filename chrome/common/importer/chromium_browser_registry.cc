// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/common/importer/chromium_browser_registry.h"

#include <array>

#include "base/check.h"
#include "base/strings/strcat.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_MAC)
#include "base/apple/foundation_util.h"
#endif

namespace importer {

namespace {

// Directories and keychain names come from each browser's public source or
// documentation; rows with paths_confirmed = false have not been checked on a
// machine yet (design D7) and stay hidden by default.
//
// Chrome's channels share one keychain item: keychain_password_mac.mm uses
// "Chrome Safe Storage" / "Chrome" for every Google Chrome branded build.
constexpr auto kBrowsers = std::to_array<ChromiumBrowserInfo>({
    {
        .id = "chrome",
        .display_name = "Google Chrome",
        .user_data_dir = "Google/Chrome",
        .bundle_id = "com.google.Chrome",
        .layout = ChromiumProfileLayout::kStandard,
        .keychain_service = "Chrome Safe Storage",
        .keychain_account = "Chrome",
        .paths_confirmed = true,
    },
    {
        .id = "chrome_beta",
        .display_name = "Google Chrome Beta",
        .user_data_dir = "Google/Chrome Beta",
        .bundle_id = "com.google.Chrome.beta",
        .layout = ChromiumProfileLayout::kStandard,
        .keychain_service = "Chrome Safe Storage",
        .keychain_account = "Chrome",
        .paths_confirmed = true,
    },
    {
        .id = "chrome_canary",
        .display_name = "Google Chrome Canary",
        .user_data_dir = "Google/Chrome Canary",
        .bundle_id = "com.google.Chrome.canary",
        .layout = ChromiumProfileLayout::kStandard,
        .keychain_service = "Chrome Safe Storage",
        .keychain_account = "Chrome",
        .paths_confirmed = true,
    },
    {
        .id = "chromium",
        .display_name = "Chromium",
        .user_data_dir = "Chromium",
        .bundle_id = "org.chromium.Chromium",
        .layout = ChromiumProfileLayout::kStandard,
        .keychain_service = "Chromium Safe Storage",
        .keychain_account = "Chromium",
        .paths_confirmed = true,
    },
    {
        .id = "brave",
        .display_name = "Brave",
        .user_data_dir = "BraveSoftware/Brave-Browser",
        .bundle_id = "com.brave.Browser",
        .layout = ChromiumProfileLayout::kStandard,
        .keychain_service = "Brave Safe Storage",
        .keychain_account = "Brave",
        .paths_confirmed = true,
    },
    {
        .id = "edge",
        .display_name = "Microsoft Edge",
        .user_data_dir = "Microsoft Edge",
        .bundle_id = "com.microsoft.edgemac",
        .layout = ChromiumProfileLayout::kStandard,
        .keychain_service = "Microsoft Edge Safe Storage",
        .keychain_account = "Microsoft Edge",
        .paths_confirmed = true,
    },
    {
        .id = "vivaldi",
        .display_name = "Vivaldi",
        .user_data_dir = "Vivaldi",
        .bundle_id = "com.vivaldi.Vivaldi",
        .layout = ChromiumProfileLayout::kStandard,
        .keychain_service = "Vivaldi Safe Storage",
        .keychain_account = "Vivaldi",
        .paths_confirmed = true,
    },
    {
        .id = "opera",
        .display_name = "Opera",
        .user_data_dir = "com.operasoftware.Opera",
        .bundle_id = "com.operasoftware.Opera",
        .layout = ChromiumProfileLayout::kOperaFlat,
        .keychain_service = "Opera Safe Storage",
        .keychain_account = "Opera",
        .paths_confirmed = true,
    },
    {
        // Not in the design's confirmed table: hidden until checked.
        .id = "opera_gx",
        .display_name = "Opera GX",
        .user_data_dir = "com.operasoftware.OperaGX",
        .bundle_id = "com.operasoftware.OperaGX",
        .layout = ChromiumProfileLayout::kOperaFlat,
        .keychain_service = "Opera Safe Storage",
        .keychain_account = "Opera",
        .paths_confirmed = false,
    },
    {
        .id = "arc",
        .display_name = "Arc",
        .user_data_dir = "Arc/User Data",
        .bundle_id = "company.thebrowser.Browser",
        .layout = ChromiumProfileLayout::kStandard,
        .keychain_service = "Arc Safe Storage",
        .keychain_account = "Arc",
        .paths_confirmed = true,
    },
    {
        // D7: every name here is a guess until confirmed on a test machine.
        .id = "dia",
        .display_name = "Dia",
        .user_data_dir = "Dia/User Data",
        .bundle_id = "company.thebrowser.dia",
        .layout = ChromiumProfileLayout::kStandard,
        .keychain_service = "Dia Safe Storage",
        .keychain_account = "Dia",
        .paths_confirmed = false,
    },
});

// Set only by ScopedChromiumImportRootOverride, in tests.
const base::FilePath* g_import_root_override = nullptr;

}  // namespace

base::span<const ChromiumBrowserInfo> GetAllChromiumBrowsers() {
  return kBrowsers;
}

std::vector<const ChromiumBrowserInfo*> GetChromiumBrowsers(
    bool include_unconfirmed) {
  std::vector<const ChromiumBrowserInfo*> result;
  for (const ChromiumBrowserInfo& browser : kBrowsers) {
    if (browser.paths_confirmed || include_unconfirmed) {
      result.push_back(&browser);
    }
  }
  return result;
}

const ChromiumBrowserInfo* FindChromiumBrowser(std::string_view id) {
  for (const ChromiumBrowserInfo& browser : kBrowsers) {
    if (browser.id == id) {
      return &browser;
    }
  }
  return nullptr;
}

base::FilePath GetChromiumUserDataDir(const base::FilePath& import_root,
                                      const ChromiumBrowserInfo& browser) {
  if (import_root.empty()) {
    return base::FilePath();
  }
  return import_root.AppendASCII(browser.user_data_dir);
}

std::string MakeChromiumImportSourceKey(std::string_view browser_id,
                                        std::string_view profile_dir) {
  if (browser_id.empty() || profile_dir.empty()) {
    return std::string();
  }
  return base::StrCat({browser_id, "/", profile_dir});
}

base::FilePath GetDefaultChromiumImportRoot() {
  if (g_import_root_override) {
    return *g_import_root_override;
  }
#if BUILDFLAG(IS_MAC)
  return base::apple::GetUserLibraryPath().AppendASCII("Application Support");
#else
  return base::FilePath();
#endif
}

ScopedChromiumImportRootOverride::ScopedChromiumImportRootOverride(
    const base::FilePath& root) {
  CHECK(!g_import_root_override);
  g_import_root_override = new base::FilePath(root);
}

ScopedChromiumImportRootOverride::~ScopedChromiumImportRootOverride() {
  delete g_import_root_override;
  g_import_root_override = nullptr;
}

}  // namespace importer
