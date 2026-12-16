// Copyright 2015 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/sessions/core/tab_restore_service_client.h"

namespace sessions {

TabRestoreServiceClient::~TabRestoreServiceClient() = default;

LiveTabContext* TabRestoreServiceClient::ResolveScopedTabRestoreContext(
    LiveTabContext* candidate,
    const tab_restore::Tab& tab,
    const tab_restore::Tab* companion) {
  return nullptr;
}

LiveTabContext* TabRestoreServiceClient::ResolveScopedTabBundleRestoreContext(
    LiveTabContext* candidate,
    const std::vector<const tab_restore::Tab*>& tabs) {
  return nullptr;
}

void TabRestoreServiceClient::OnTabRestored(const GURL& url) {}

}  // namespace sessions
