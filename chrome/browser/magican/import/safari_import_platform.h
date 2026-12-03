// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_IMPORT_SAFARI_IMPORT_PLATFORM_H_
#define CHROME_BROWSER_MAGICAN_IMPORT_SAFARI_IMPORT_PLATFORM_H_

#include <optional>
#include <string>
#include <string_view>

#include "components/user_data_importer/common/importer_data_types.h"

namespace magican::browser_import {

std::string ReadSafariFullDiskAccess();
std::optional<user_data_importer::SourceProfile> DiscoverSafariProfile(
    std::string_view full_disk_access);
std::optional<user_data_importer::SourceProfile> DiscoverSafariProfile(
    const base::FilePath& library,
    std::string_view full_disk_access);
bool OpenFullDiskAccessSettings();

}  // namespace magican::browser_import

#endif  // CHROME_BROWSER_MAGICAN_IMPORT_SAFARI_IMPORT_PLATFORM_H_
