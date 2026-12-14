// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_EXCHANGE_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_EXCHANGE_H_

#include <stdint.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "build/build_config.h"
#include "chrome/browser/magican/startup/startup_types.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/startup/startup_custody.h"
#endif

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
PlatformKeyMaterial LoadPlatformKeyBlocking();

// One loopback POST. `bearer_tag` is the SHA-256 of the bearer, computed
// before that bearer is wiped. The bearer string is not in this result.
// `status` is unset when the request was sent and the transport failed.
// A refusal before send is an empty optional and has no tag.
struct LoopbackResult {
  std::optional<int> status;
  std::string body;
  std::optional<std::array<uint8_t, 32>> bearer_tag;
};

// Blocking. Wipes the bearer and the Authorization header before return.
// `feed_first_header` adds `x-magican-feed-first: 3`. Callers capture the
// session flag on the session sequence. A non-loopback engine is not
// called. Non-2xx responses are returned.
std::optional<LoopbackResult> FetchOfflineGrantBody(
    const GURL& engine,
    std::string request_json,
    credential::SessionSource* source,
    credential::FetchTransport* transport,
    bool feed_first_header);

// Posts the claim. Does not call /startup/accept and does not store a
// bearer tag. A 2xx body is not an acknowledgement that Do, Teach, or
// Drop ran. The header is sent only when `feed_first_header` is true.
std::optional<int> PostDocumentClaim(const GURL& engine,
                                     std::string claim_json,
                                     credential::SessionSource* source,
                                     credential::FetchTransport* transport,
                                     bool feed_first_header);

// Worker entry for a document claim. Creates the loopback client itself.
// `feed_first_header` is the session flag, captured before the post.
std::optional<int> PostDocumentClaimBlocking(std::string claim_json,
                                             bool feed_first_header);

// Cold grant post. Refuses while offline grants are off. Two counted cold
// posts, then stop. StartOfflineGrantRevalidate posts the armed probe.
// A confirmed HTTP 401 retires the local grant and does not repost.
void StartOfflineGrantExchange(uintptr_t profile_key);

#if BUILDFLAG(IS_LINUX)
// Native Workspace restore has no renderer that can ask for a Personal
// grant. Share the normal cold-attempt budget, and only publish an
// authenticated answer in exactly this parent scope on the selected route.
bool StartWorkspaceColdParentGrant(uintptr_t profile_key,
                                   Scope expected,
                                   uint64_t route_revision,
                                   scoped_refptr<CustodyLiveness> window);
#endif

// One revalidate when a grant is stored and the probe is armed. Does not
// count against the two cold posts.
void StartOfflineGrantRevalidate(uintptr_t profile_key, int64_t navigation_id);

// Posts a pending retireAuthority snapshot. Not the grant completion.
void DeliverPendingRetire(uintptr_t profile_key);

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_EXCHANGE_H_
