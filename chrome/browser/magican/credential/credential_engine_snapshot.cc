// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_engine_snapshot.h"

#include <algorithm>
#include <string>

#include "base/containers/span.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "crypto/hash.h"
#include "url/gurl.h"

namespace magican::credential {

std::optional<EngineSessionTag> ReadEngineSessionTag(const GURL& origin) {
  const auto parsed = ParseApiOrigin(origin.spec());
  if (!parsed || parsed->scheme != "https") {
    return std::nullopt;
  }
  const auto account = EngineKeychainAccount(*parsed);
  if (!IsKeychainAccount(account)) {
    return std::nullopt;
  }
  auto item = CopyStoredSecret(kEngineSessionService, account,
                               /*allow_ui=*/false);
  if (!item.has_value() || !*item) {
    return std::nullopt;
  }
  auto token = DecodeEngineSession(*parsed, **item);
  std::ranges::fill(base::span(**item), '\0');
  if (!token.has_value() || !*token) {
    return std::nullopt;
  }
  const auto tag = crypto::hash::Sha256(**token);
  std::ranges::fill(base::span(**token), '\0');
  return tag;
}

}  // namespace magican::credential
