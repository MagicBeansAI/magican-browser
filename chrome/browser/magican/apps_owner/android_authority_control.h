// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_AUTHORITY_CONTROL_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_AUTHORITY_CONTROL_H_

#include <string>
#include <string_view>

#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/apps_owner/android_enrollment_control.h"

namespace magican::apps_owner {

enum class AndroidAuthorityControl {
  kPropose,
  kPending,
  kConfirmProposal,
  kBeginRecovery,
  kConfirmRecovery,
};

using SendAndroidOwnerRequest =
    base::FunctionRef<base::expected<std::string, std::string>(
        SignedAndroidEnrollmentRequest)>;

// Blocking. The caller admits a trusted This Mac click and pins the local
// engine. Only the browser-owned review display is returned to Settings.
base::DictValue RunAndroidAuthorityControl(
    AndroidAuthorityControl action,
    const base::DictValue& args,
    std::string_view engine_origin,
    base::FunctionRef<bool()> scope_current,
    SendAndroidOwnerRequest send);

// Shares the authority-control serializer with confirmation. The callback
// sends the existing signed cancellation after its displayed review is dropped.
base::DictValue RunAndroidEnrollmentCancellation(
    std::string_view engine_origin,
    std::string_view enrollment_id,
    base::FunctionRef<base::DictValue()> cancel);

namespace internal {

struct AndroidDeliveryIdentity {
  std::string_view origin;
  std::string_view generation;
  std::string_view latest_digest;
  std::string_view accepted_digest;
};

// Removes both signed records only when the recovery acknowledgement
// exactly covers the retained decision's committed authority head.
bool ClearRecoveredAndroidDecision(std::string_view acknowledgement,
                                   const AndroidDeliveryIdentity& decision,
                                   const AndroidDeliveryIdentity& recovery,
                                   base::DictValue& journal);

bool MatchesAndroidReview(const base::DictValue& display,
                          const base::DictValue& args,
                          bool recovery);
base::DictValue CommitAdmittedAndroidDecision(
    base::expected<void, std::string> admission,
    base::FunctionRef<base::DictValue()> commit);

}  // namespace internal

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_AUTHORITY_CONTROL_H_
