// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_PACKAGED_EXCHANGE_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_PACKAGED_EXCHANGE_H_

#include <stddef.h>
#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback_forward.h"
#include "base/time/time.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/startup/startup_custody.h"
#include "chrome/browser/magican/startup/startup_session.h"

namespace magican::startup {

// Register the currently bound browser profile for route retirement.
void ObservePackagedRoute(const CustodyOwner& owner, uintptr_t profile_key);

// Browser sequence. The callback recognizes only the admitted document and
// navigation. A tab cannot rearm another tab's profile budget.
bool StartPackagedAcquisition(const CustodyOwner& owner,
                              uintptr_t profile_key,
                              scoped_refptr<CustodyLiveness> document,
                              base::RepeatingCallback<bool()> document_current,
                              bool explicit_retry);
std::optional<base::TimeDelta> PackagedRetryDelay(size_t retries);

void RetirePackagedCredential(const CustodyOwner& owner,
                              uintptr_t profile_key,
                              std::optional<BearerTag> expected,
                              bool logout,
                              base::OnceCallback<void(CustodyResult)> done);

// Blocking queue-claim post. Only an active, matching packaged custody item
// can authenticate it.
std::optional<int> PostPackagedClaim(const CustodyOwner& owner,
                                     CustodyTicket ticket,
                                     std::string body,
                                     bool feed_first_header);

inline constexpr std::string_view kWelcomeProfileCompletionPath =
    "/api/magician/v2/startup/welcome-completion";

// Blocking, direct loopback only. The supplied proof must match the profile's
// current custody credential. The caller also rechecks the live grant before
// publishing the result in its document.
std::optional<credential::InboundHttp> FetchWelcomeProfile(
    const CustodyOwner& owner,
    const CustodyTicket& ticket,
    const StartupSession::WelcomeProfileProof& proof,
    std::string_view path,
    std::optional<std::string> body);

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_PACKAGED_EXCHANGE_H_
