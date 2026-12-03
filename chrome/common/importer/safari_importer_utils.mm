// Copyright 2013 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/common/importer/safari_importer_utils.h"

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "components/user_data_importer/common/importer_data_types.h"

bool SafariImporterCanImport(const base::FilePath& library_dir,
                             uint16_t* services_supported) {
  DCHECK(services_supported);
  *services_supported = user_data_importer::NONE;

  const base::FilePath safari_dir = library_dir.AppendASCII("Safari");
  if (base::PathIsReadable(safari_dir.AppendASCII("Bookmarks.plist"))) {
    *services_supported |= user_data_importer::FAVORITES;
  }
  if (base::PathIsReadable(safari_dir.AppendASCII("History.db"))) {
    *services_supported |= user_data_importer::HISTORY;
  }

  return *services_supported != user_data_importer::NONE;
}
