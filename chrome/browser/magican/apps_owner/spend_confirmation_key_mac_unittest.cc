// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/spend_confirmation_key_mac.h"

#include <optional>
#include <string>

#include "base/containers/span.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

TEST(SpendConfirmationKeyMacTest, RefusesChangedTermsWithoutTouchId) {
  const auto now = base::Time::FromMillisecondsSinceUnixEpoch(1780000000000LL);
  const auto expiry = now + base::Minutes(1);
  const SpendConfirmationBinding expected{
      .principal = "owner",
      .workspace = "personal",
      .device_id = "this-mac",
      .enrolled_key_id = "key",
      .approval_id = "approval",
      .plan_hash = "current-plan",
      .step_id = "checkout",
      .execution_id = "execution",
      .capture_id = std::nullopt,
      .reviewed_amount_minor = 2500,
      .reviewed_currency = "USD",
      .expires_at = expiry,
  };
  const auto original = base::DictValue()
                            .Set("audience", "magican.device-confirmation.v1")
                            .Set("principal", "owner")
                            .Set("workspace", "personal")
                            .Set("device_id", "this-mac")
                            .Set("key_id", "key")
                            .Set("approval_id", "approval")
                            .Set("plan_hash", "current-plan")
                            .Set("step_id", "checkout")
                            .Set("execution_id", "execution")
                            .Set("capture_id", base::Value())
                            .Set("amount_minor", 2500)
                            .Set("currency", "USD")
                            .Set("expires_at_ms", "EXPIRY_MS");
  const auto encode = [expiry](const base::DictValue& terms) {
    auto json = base::WriteJson(terms).value_or(std::string());
    base::ReplaceSubstringsAfterOffset(
        &json, 0, "\"EXPIRY_MS\"",
        base::NumberToString(expiry.InMillisecondsSinceUnixEpoch()));
    return json;
  };
  const auto original_json = encode(original);
  const auto valid = internal::SpendConfirmationReason(
      base::as_byte_span(original_json), expected, now);
  ASSERT_TRUE(valid.has_value());
  EXPECT_EQ(*valid, "Confirm spending 2500 minor units (USD)");
  for (const char* field : {"workspace", "device_id", "key_id", "approval_id",
                            "plan_hash", "step_id", "execution_id", "capture_id",
                            "amount_minor", "currency", "expires_at_ms"}) {
    SCOPED_TRACE(field);
    auto changed = original.Clone();
    changed.Set(field, "changed");
    const auto serialized = encode(changed);
    ASSERT_FALSE(serialized.empty());
    const auto result = internal::SpendConfirmationReason(
        base::as_byte_span(serialized), expected, now);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), SpendConfirmationKeyError::kChallengeMismatch);
  }
  const auto stale = internal::SpendConfirmationReason(
      base::as_byte_span(original_json), expected, expiry);
  ASSERT_FALSE(stale.has_value());
  EXPECT_EQ(stale.error(), SpendConfirmationKeyError::kChallengeExpired);
}

}  // namespace
}  // namespace magican::apps_owner
