// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/import/safari_import_platform.h"

#include "base/apple/foundation_util.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/os/url_handler_mac.h"
#include "chrome/common/importer/safari_importer_utils.h"
#include "url/gurl.h"

namespace magican::browser_import {

std::string ReadSafariFullDiskAccess() {
  return credential::ReadMacFullDiskAccess();
}

std::optional<user_data_importer::SourceProfile> DiscoverSafariProfile(
    std::string_view full_disk_access) {
  if (full_disk_access != "granted") {
    return std::nullopt;
  }
  return DiscoverSafariProfile(base::apple::GetUserLibraryPath(),
                               full_disk_access);
}

std::optional<user_data_importer::SourceProfile> DiscoverSafariProfile(
    const base::FilePath& library,
    std::string_view full_disk_access) {
  uint16_t items = user_data_importer::NONE;
  if (full_disk_access != "granted" || library.empty() ||
      !SafariImporterCanImport(library, &items)) {
    return std::nullopt;
  }
  user_data_importer::SourceProfile profile;
  profile.importer_name = u"Safari";
  profile.importer_type = user_data_importer::TYPE_SAFARI;
  profile.source_path = library.AppendASCII("Safari");
  profile.services_supported = items;
  profile.browser_id = "safari";
  profile.profile_dir = "default";
  profile.profile = u"Safari";
  profile.last_used = true;
  return profile;
}

bool OpenFullDiskAccessSettings() {
  return os::BrowserUrlHandler()
      .Open(GURL("x-apple.systempreferences:com.apple.preference.security?"
                 "Privacy_AllFiles"))
      .has_value();
}

}  // namespace magican::browser_import
