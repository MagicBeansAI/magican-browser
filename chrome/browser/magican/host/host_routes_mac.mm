// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_routes.h"

#include "chrome/browser/magican/credential/credential_mac.h"

namespace magican::host {

PermissionWords ReadBrowserPermissionWords(BrowserPermissionRows rows) {
  PermissionWords words;
  const auto tcc = credential::CreateMacTccStatus();
  if ((rows.screen_recording || rows.full_disk_access) && tcc) {
    const credential::TccStatuses granted = tcc->Read();
    if (rows.screen_recording) {
      words.screen_recording = granted.screen_recording;
    }
    if (rows.full_disk_access) {
      words.full_disk_access = granted.full_disk_access;
    }
  }
  return words;
}

}  // namespace magican::host
