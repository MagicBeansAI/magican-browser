// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/user_data_importer/utility/safari_data_import_client.h"

namespace user_data_importer {

void SafariDataImportClient::OnBookmarksAndReadingListImported(
    size_t bookmarks,
    size_t reading_list) {
  OnBookmarksImported(bookmarks + reading_list);
}

void SafariDataImportClient::OnHistoryImportFailed(size_t count) {
  OnHistoryImported(count);
}

}  // namespace user_data_importer
