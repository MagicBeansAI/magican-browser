// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_safe_storage_key_cache.h"

#include <utility>

ChromiumSafeStorageKeyCache::ChromiumSafeStorageKeyCache() = default;

ChromiumSafeStorageKeyCache::~ChromiumSafeStorageKeyCache() = default;

base::expected<importer::SafeStorageKey, importer::SafeStorageKeyStatus>
ChromiumSafeStorageKeyCache::GetOrRead(const std::string& browser_id,
                                       importer::SafeStorageKeyReader reader) {
  base::AutoLock auto_lock(lock_);
  auto it = results_.find(browser_id);
  if (it == results_.end()) {
    it = results_.emplace(browser_id, std::move(reader).Run()).first;
  }
  if (!it->second.has_value()) {
    return base::unexpected(it->second.error());
  }
  return it->second->Clone();
}
