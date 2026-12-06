// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/apps_owner_dispatcher.h"

#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "chrome/browser/magican/apps_owner/android_owner_status.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"

namespace magican::apps_owner {
namespace {

credential::AppsOwnerReply Dispatch(credential::AppsOwnerOperation operation,
                                   std::string_view body,
                                   int /*wake_fd*/) {
  if (operation != credential::AppsOwnerOperation::kAndroidOwnerStatus) {
    return {503, R"({"error":"Native Apps operation unavailable"})"};
  }
  // A status read can recover an interrupted authority commit. Take the
  // selected owner lock for that entire operation, including receipt signing.
  auto owner = OwnerStore::OpenForBrowser();
  if (!owner) {
    return {503, R"({"error":"Browser Apps owner unavailable"})"};
  }
  auto reply = ReadAndroidOwnerStatus(*owner, body);
  if (!reply) {
    return {409, R"({"error":"Android authority status unavailable"})"};
  }
  return {200, std::move(*reply)};
}

}  // namespace

credential::AppsOwnerHandler CreateAppsOwnerHandler() {
  return base::BindRepeating(&Dispatch);
}

}  // namespace magican::apps_owner
