// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_IMPORTER_CHROMIUM_SAFE_STORAGE_KEY_CACHE_H_
#define CHROME_BROWSER_IMPORTER_CHROMIUM_SAFE_STORAGE_KEY_CACHE_H_

#include <map>
#include <string>

#include "base/memory/ref_counted.h"
#include "base/synchronization/lock.h"
#include "base/thread_annotations.h"
#include "base/types/expected.h"
#include "chrome/browser/importer/chromium_password_decryptor.h"

// One Safe Storage key read per source browser for a whole import run, so
// importing three Chrome profiles shows one macOS prompt, not three. All of
// a browser's profiles share its key.
//
// The import run owns it (one per run, passed to each password session) and
// drops it when the run ends; the cached keys are zeroed then. The outcome of
// a failed read is cached too: after "Deny" the other profiles of that browser
// are skipped without asking again.
//
// Used from the worker threads that decrypt; internally locked. A read holds
// the lock while macOS shows its prompt, so a second profile of the same
// browser waits for the first answer instead of prompting in parallel.
class ChromiumSafeStorageKeyCache
    : public base::RefCountedThreadSafe<ChromiumSafeStorageKeyCache> {
 public:
  ChromiumSafeStorageKeyCache();
  ChromiumSafeStorageKeyCache(const ChromiumSafeStorageKeyCache&) = delete;
  ChromiumSafeStorageKeyCache& operator=(const ChromiumSafeStorageKeyCache&) =
      delete;

  // Returns `browser_id`'s key (a copy) or its cached failure; runs `reader`
  // only for the first request for that browser. Blocking.
  base::expected<importer::SafeStorageKey, importer::SafeStorageKeyStatus>
  GetOrRead(const std::string& browser_id,
            importer::SafeStorageKeyReader reader);

 private:
  friend class base::RefCountedThreadSafe<ChromiumSafeStorageKeyCache>;
  ~ChromiumSafeStorageKeyCache();

  base::Lock lock_;
  // SafeStorageKey zeroes itself when the map is destroyed.
  std::map<
      std::string,
      base::expected<importer::SafeStorageKey, importer::SafeStorageKeyStatus>>
      results_ GUARDED_BY(lock_);
};

#endif  // CHROME_BROWSER_IMPORTER_CHROMIUM_SAFE_STORAGE_KEY_CACHE_H_
