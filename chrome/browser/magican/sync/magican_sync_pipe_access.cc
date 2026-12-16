// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_pipe_access.h"

#include <utility>

#include "base/no_destructor.h"

namespace magican::sync {

namespace {

SyncPipeAccessProvider& Provider() {
  static base::NoDestructor<SyncPipeAccessProvider> provider;
  return *provider;
}

}  // namespace

SyncPipeAccess::SyncPipeAccess() = default;
SyncPipeAccess::SyncPipeAccess(const SyncPipeAccess&) = default;
SyncPipeAccess& SyncPipeAccess::operator=(const SyncPipeAccess&) = default;
SyncPipeAccess::~SyncPipeAccess() = default;

void SetSyncPipeAccessProvider(SyncPipeAccessProvider provider) {
  Provider() = std::move(provider);
}

std::optional<SyncPipeAccess> GetSyncPipeAccess(
    const std::optional<SyncPipeScope>& scope) {
  if (!Provider()) {
    return std::nullopt;
  }
  return Provider().Run(scope);
}

}  // namespace magican::sync
