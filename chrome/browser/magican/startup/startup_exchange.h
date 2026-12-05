// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_EXCHANGE_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_EXCHANGE_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "chrome/browser/magican/startup/startup_types.h"
#include "url/gurl.h"

namespace magican::credential {
class FetchTransport;
class SessionSource;
}  // namespace magican::credential

namespace magican::startup {

// Platform AES key. The stored secret is the key, never the projection.
// `kError` does not fall back to a file.
enum class KeyReadKind { kMissing, kError, kValue };

struct KeyReadResult {
  KeyReadKind kind = KeyReadKind::kError;
  std::string value;
};

class PlatformKeyStore {
 public:
  virtual ~PlatformKeyStore() = default;
  virtual KeyReadResult Read() = 0;
  virtual bool Write(std::string_view hex_key) = 0;
};

struct PlatformKeyMaterial {
  bool ok = false;
  KeyKind kind = KeyKind::kMissing;
  std::string key_id;
  std::vector<uint8_t> key;
};

PlatformKeyMaterial LoadOrCreatePlatformKey(PlatformKeyStore* store);

// Blocking. Wipes the bearer and the Authorization header before it returns.
// A non-loopback engine is not called.
std::optional<std::string> FetchOfflineGrantBody(
    const GURL& engine,
    std::string request_json,
    credential::SessionSource* source,
    credential::FetchTransport* transport);

// Posts the claim. Does not call /startup/accept. A 2xx body is not an
// acknowledgement that Do, Teach, or Drop ran.
std::optional<int> PostDocumentClaim(const GURL& engine,
                                     std::string claim_json,
                                     credential::SessionSource* source,
                                     credential::FetchTransport* transport);

// UI sequence. Loads the platform key off-thread, then posts the grant.
// Refuses before that work while offline grants are off. At most two posts
// per profile once the gate is open. A withheld grant is not retried.
void StartOfflineGrantExchange(uintptr_t profile_key);

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_EXCHANGE_H_
