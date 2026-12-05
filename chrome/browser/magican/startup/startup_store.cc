// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/startup_store.h"

namespace magican::startup {

std::optional<StartupRecord> MemoryStartupStore::Read(
    std::string_view profile_id) {
  const auto it = records_.find(profile_id);
  if (it == records_.end()) {
    return std::nullopt;
  }
  return it->second;
}

bool MemoryStartupStore::Write(std::string_view profile_id,
                               const StartupRecord& record) {
  records_.insert_or_assign(std::string(profile_id), record);
  return true;
}

const StartupRecord* MemoryStartupStore::Find(
    std::string_view profile_id) const {
  const auto it = records_.find(profile_id);
  if (it == records_.end()) {
    return nullptr;
  }
  return &it->second;
}

}  // namespace magican::startup
