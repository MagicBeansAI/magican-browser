// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_ENGINE_SNAPSHOT_H_
#define CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_ENGINE_SNAPSHOT_H_

#include <array>
#include <cstdint>
#include <optional>

class GURL;

namespace magican::credential {

// Browser-internal equality tag for the current origin-bound engine session.
// A signed-out, invalid or inaccessible Keychain item has no tag. Blocking,
// non-prompting. The tag stays in the native session observer.
using EngineSessionTag = std::array<uint8_t, 32>;

std::optional<EngineSessionTag> ReadEngineSessionTag(const GURL& origin);

}  // namespace magican::credential

#endif  // CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_ENGINE_SNAPSHOT_H_
