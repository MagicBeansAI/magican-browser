// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_safe_storage_key_cache.h"

#include <string>

#include "base/functional/bind.h"
#include "base/memory/scoped_refptr.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace {

using importer::SafeStorageKey;
using importer::SafeStorageKeyStatus;

importer::SafeStorageKeyReader CountingReader(int* reads, bool succeed) {
  return base::BindOnce(
      [](int* reads,
         bool succeed) -> base::expected<SafeStorageKey, SafeStorageKeyStatus> {
        ++*reads;
        if (!succeed) {
          return base::unexpected(SafeStorageKeyStatus::kDenied);
        }
        return importer::DeriveSafeStorageKey(
            base::as_byte_span(std::string("fixture")));
      },
      base::Unretained(reads), succeed);
}

TEST(ChromiumSafeStorageKeyCacheTest, OneReadPerBrowser) {
  auto cache = base::MakeRefCounted<ChromiumSafeStorageKeyCache>();
  int chrome_reads = 0;
  auto first = cache->GetOrRead("chrome", CountingReader(&chrome_reads, true));
  auto second = cache->GetOrRead("chrome", CountingReader(&chrome_reads, true));
  ASSERT_TRUE(first.has_value());
  ASSERT_TRUE(second.has_value());
  EXPECT_EQ(1, chrome_reads);
  EXPECT_EQ(first->bytes(), second->bytes());

  int brave_reads = 0;
  EXPECT_TRUE(cache->GetOrRead("brave", CountingReader(&brave_reads, true))
                  .has_value());
  EXPECT_EQ(1, brave_reads);
}

TEST(ChromiumSafeStorageKeyCacheTest, DenialIsCachedToo) {
  auto cache = base::MakeRefCounted<ChromiumSafeStorageKeyCache>();
  int reads = 0;
  auto first = cache->GetOrRead("edge", CountingReader(&reads, false));
  auto second = cache->GetOrRead("edge", CountingReader(&reads, true));
  ASSERT_FALSE(first.has_value());
  ASSERT_FALSE(second.has_value());
  EXPECT_EQ(SafeStorageKeyStatus::kDenied, second.error());
  EXPECT_EQ(1, reads);
}

}  // namespace
