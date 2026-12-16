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
  auto payment_binding = expected;
  payment_binding.payment =
      SpendPaymentPayee{"verified-payee", "Studio Supply", 2};
  auto paid = original.Clone();
  paid.Set("payment", base::DictValue()
                          .Set("payee_id", "verified-payee")
                          .Set("display_name", "Studio Supply")
                          .Set("amount_scale", 2));
  const auto paid_json = encode(paid);
  const auto pay_reason = internal::SpendConfirmationReason(
      base::as_byte_span(paid_json), payment_binding, now);
  ASSERT_TRUE(pay_reason.has_value());
  EXPECT_EQ(*pay_reason, "Confirm payment of USD 25.00 to Studio Supply");
  EXPECT_FALSE(internal::SpendConfirmationReason(base::as_byte_span(paid_json),
                                                 expected, now)
                   .has_value());
  EXPECT_FALSE(internal::SpendConfirmationReason(
                   base::as_byte_span(original_json), payment_binding, now)
                   .has_value());
  const auto rejects_changed_payment = [&](const base::DictValue& terms) {
    const auto changed_json = encode(terms);
    EXPECT_FALSE(internal::SpendConfirmationReason(
                     base::as_byte_span(changed_json), payment_binding, now)
                     .has_value());
  };
  for (const char* field : {"payee_id", "display_name"}) {
    SCOPED_TRACE(field);
    auto changed = paid.Clone();
    changed.FindDict("payment")->Set(field, "changed");
    rejects_changed_payment(changed);
  }
  auto changed_scale = paid.Clone();
  changed_scale.FindDict("payment")->Set("amount_scale", 3);
  rejects_changed_payment(changed_scale);

  auto page_read_binding = payment_binding;
  page_read_binding.payment->read_from_page = true;
  page_read_binding.capture_id = "prepared-payment";
  auto page_read_terms = paid.Clone();
  page_read_terms.Set("capture_id", "prepared-payment");
  page_read_terms.FindDict("payment")->Set("source", "page_read");
  const auto page_read_json = encode(page_read_terms);
  const auto page_read_reason = internal::SpendConfirmationReason(
      base::as_byte_span(page_read_json), page_read_binding, now);
  ASSERT_TRUE(page_read_reason.has_value());
  EXPECT_EQ(*page_read_reason,
            "Confirm payment of USD 25.00 to Studio Supply. Read from this "
            "page. No payment provider verified these terms.");
  auto provider_binding = payment_binding;
  provider_binding.capture_id = page_read_binding.capture_id;
  EXPECT_FALSE(internal::SpendConfirmationReason(
                   base::as_byte_span(page_read_json), provider_binding, now)
                   .has_value());
  const auto rejects_changed_page_payment = [&](const base::DictValue& terms) {
    const auto serialized = encode(terms);
    EXPECT_FALSE(internal::SpendConfirmationReason(
                     base::as_byte_span(serialized), page_read_binding, now)
                     .has_value());
  };
  for (const char* field : {"execution_id", "capture_id", "currency"}) {
    SCOPED_TRACE(field);
    auto changed = page_read_terms.Clone();
    changed.Set(field, "another");
    rejects_changed_page_payment(changed);
  }
  auto changed_amount = page_read_terms.Clone();
  changed_amount.Set("amount_minor", 2501);
  rejects_changed_page_payment(changed_amount);
  for (const char* field : {"payee_id", "display_name"}) {
    SCOPED_TRACE(field);
    auto changed = page_read_terms.Clone();
    changed.FindDict("payment")->Set(field, "another");
    rejects_changed_page_payment(changed);
  }
  auto unbound = page_read_binding;
  unbound.execution_id.reset();
  unbound.capture_id.reset();
  auto unbound_terms = page_read_terms.Clone();
  unbound_terms.Set("execution_id", base::Value());
  unbound_terms.Set("capture_id", base::Value());
  const auto unbound_json = encode(unbound_terms);
  EXPECT_FALSE(internal::SpendConfirmationReason(
                   base::as_byte_span(unbound_json), unbound, now)
                   .has_value());
  auto without_source = page_read_terms.Clone();
  without_source.FindDict("payment")->Remove("source");
  rejects_changed_page_payment(without_source);
  for (const auto* source : {"provider", "unknown"}) {
    auto changed = page_read_terms.Clone();
    changed.FindDict("payment")->Set("source", source);
    const auto changed_json = encode(changed);
    EXPECT_FALSE(internal::SpendConfirmationReason(
                     base::as_byte_span(changed_json), page_read_binding, now)
                     .has_value());
  }

  EXPECT_EQ(FormatSpendPaymentAmount(5, "USD", 2), "USD 0.05");
  EXPECT_EQ(FormatSpendPaymentAmount(UINT64_MAX, "JPY", 0),
            "JPY 18446744073709551615");

  const auto stale = internal::SpendConfirmationReason(
      base::as_byte_span(original_json), expected, expiry);
  ASSERT_FALSE(stale.has_value());
  EXPECT_EQ(stale.error(), SpendConfirmationKeyError::kChallengeExpired);
}

}  // namespace
}  // namespace magican::apps_owner
