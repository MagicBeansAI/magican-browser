// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_API_KEYS_TEST_ACCESS_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_API_KEYS_TEST_ACCESS_H_

#include <string>
#include <string_view>

#include "base/types/expected.h"
#include "base/types/pass_key.h"
#include "chrome/browser/magican/runtime/container_api_keys.h"

namespace magican::runtime {

// The unit tests' key to the [api_keys] reader (self r1 I3). This header is
// a source of the testonly :unit_tests target only, so no production
// target can include it.
class ContainerApiKeysTestAccess {
 public:
  static base::expected<ContainerApiKeys, std::string> Read(
      std::string_view toml) {
    return ReadContainerApiKeys(base::PassKey<ContainerApiKeysTestAccess>(),
                                toml);
  }
};

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_API_KEYS_TEST_ACCESS_H_
