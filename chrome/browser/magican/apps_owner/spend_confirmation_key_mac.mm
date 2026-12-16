// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/spend_confirmation_key_mac.h"

#import <Foundation/Foundation.h>
#import <LocalAuthentication/LocalAuthentication.h>
#import <Security/Security.h>

#include <algorithm>
#include <optional>

#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/base64.h"
#include "base/containers/to_vector.h"
#include "base/memory/ref_counted.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/synchronization/waitable_event.h"
#include "base/threading/scoped_blocking_call.h"
#include "crypto/apple/keychain_v2.h"
#include "crypto/hash.h"
#include "crypto/keypair.h"

namespace magican::apps_owner {
namespace {

using base::apple::ScopedCFTypeRef;
using crypto::apple::KeychainV2;

constexpr std::string_view kApplicationTag =
    "browser.magican.spend-confirmation.v1";
constexpr std::string_view kPaymentApplicationTag =
    "browser.magican.spend-confirmation.user-presence.v1";
constexpr size_t kP256PointBytes = 65;
constexpr size_t kMaxChallengeBytes = 4096;
constexpr base::TimeDelta kMaxChallengeLifetime = base::Minutes(2);

std::string JsonString(NSDictionary* terms, NSString* key) {
  NSString* value = base::apple::ObjCCast<NSString>(terms[key]);
  return value ? base::SysNSStringToUTF8(value) : std::string();
}

// Use Foundation's integer representation so large signed terms are never
// rounded through a double. A false or true is also an NSNumber in ObjC.
std::optional<uint64_t> JsonUnsigned(NSDictionary* terms, NSString* key) {
  NSNumber* value = base::apple::ObjCCast<NSNumber>(terms[key]);
  uint64_t result = 0;
  if (!value || CFGetTypeID((__bridge CFTypeRef)value) == CFBooleanGetTypeID() ||
      !base::StringToUint64(base::SysNSStringToUTF8(value.stringValue), &result)) {
    return std::nullopt;
  }
  return result;
}

bool MatchesOptionalId(NSDictionary* terms,
                       NSString* key,
                       std::optional<std::string_view> expected) {
  return expected ? !expected->empty() && JsonString(terms, key) == *expected
                  : terms[key] == [NSNull null];
}

bool BoundedVisiblePaymentName(std::string_view value, size_t limit) {
  if (value.empty() || value.size() > limit || !base::IsStringUTF8(value)) {
    return false;
  }
  const auto text = base::UTF8ToUTF16(value);
  return base::TrimWhitespace(text, base::TRIM_ALL) == text &&
         std::ranges::none_of(text, [](char16_t c) {
           return c < 0x20 || (c >= 0x7f && c <= 0x9f) || c == 0x061c ||
                  c == 0x180e || c == 0xfeff || (c >= 0x200b && c <= 0x200f) ||
                  (c >= 0x2028 && c <= 0x202e) || (c >= 0x2060 && c <= 0x206f);
         });
}

}  // namespace

bool IsValidSpendPaymentPayee(const SpendPaymentPayee& payee) {
  return BoundedVisiblePaymentName(payee.payee_id, 256) &&
         BoundedVisiblePaymentName(payee.display_name, 120) &&
         payee.amount_scale <= 4;
}

std::string FormatSpendPaymentAmount(uint64_t amount_minor,
                                     std::string_view currency,
                                     uint32_t scale) {
  if (!amount_minor || scale > 4 || currency.size() != 3 ||
      !base::ContainsOnlyChars(currency, "ABCDEFGHIJKLMNOPQRSTUVWXYZ")) {
    return {};
  }
  auto digits = base::NumberToString(amount_minor);
  if (scale > 0) {
    if (digits.size() <= scale) {
      digits.insert(0, scale + 1 - digits.size(), '0');
    }
    digits.insert(digits.size() - scale, 1, '.');
  }
  return std::string(currency) + " " + digits;
}

namespace internal {

base::expected<std::string, SpendConfirmationKeyError> SpendConfirmationReason(
    base::span<const uint8_t> challenge,
    const SpendConfirmationBinding& binding,
    base::Time now) {
  if (binding.expires_at <= now ||
      binding.expires_at - now > kMaxChallengeLifetime) {
    return base::unexpected(SpendConfirmationKeyError::kChallengeExpired);
  }
  if (challenge.empty() || challenge.size() > kMaxChallengeBytes ||
      binding.principal.empty() || binding.workspace.empty() ||
      binding.device_id.empty() || binding.enrolled_key_id.empty() ||
      binding.approval_id.empty() || binding.plan_hash.empty() ||
      binding.step_id.empty()) {
    return base::unexpected(SpendConfirmationKeyError::kChallengeMismatch);
  }
  NSData* encoded = [NSData dataWithBytes:challenge.data()
                                  length:challenge.size()];
  NSDictionary* terms = base::apple::ObjCCast<NSDictionary>(
      [NSJSONSerialization JSONObjectWithData:encoded options:0 error:nullptr]);
  const auto expiry = JsonUnsigned(terms, @"expires_at_ms");
  const auto amount = JsonUnsigned(terms, @"amount_minor");
  const auto currency = JsonString(terms, @"currency");
  const auto expected_expiry =
      static_cast<uint64_t>(binding.expires_at.InMillisecondsSinceUnixEpoch());
  if (!terms || !expiry || *expiry != expected_expiry ||
      !amount || *amount == 0 || *amount != binding.reviewed_amount_minor ||
      currency.size() != 3 ||
      !base::ContainsOnlyChars(currency, "ABCDEFGHIJKLMNOPQRSTUVWXYZ") ||
      currency != binding.reviewed_currency ||
      JsonString(terms, @"audience") != "magican.device-confirmation.v1" ||
      JsonString(terms, @"principal") != binding.principal ||
      JsonString(terms, @"workspace") != binding.workspace ||
      JsonString(terms, @"device_id") != binding.device_id ||
      JsonString(terms, @"key_id") != binding.enrolled_key_id ||
      JsonString(terms, @"approval_id") != binding.approval_id ||
      JsonString(terms, @"plan_hash") != binding.plan_hash ||
      JsonString(terms, @"step_id") != binding.step_id ||
      !MatchesOptionalId(terms, @"execution_id", binding.execution_id) ||
      !MatchesOptionalId(terms, @"capture_id", binding.capture_id)) {
    return base::unexpected(SpendConfirmationKeyError::kChallengeMismatch);
  }
  if (binding.payment) {
    const auto& payment = *binding.payment;
    NSDictionary* signed_payment =
        base::apple::ObjCCast<NSDictionary>(terms[@"payment"]);
    if ((payment.read_from_page &&
         (!binding.execution_id || !binding.capture_id)) ||
        !IsValidSpendPaymentPayee(payment) || !signed_payment ||
        signed_payment.count != (payment.read_from_page ? 4u : 3u) ||
        (payment.read_from_page &&
         JsonString(signed_payment, @"source") != "page_read") ||
        JsonString(signed_payment, @"payee_id") != payment.payee_id ||
        JsonString(signed_payment, @"display_name") != payment.display_name ||
        JsonUnsigned(signed_payment, @"amount_scale") != payment.amount_scale) {
      return base::unexpected(SpendConfirmationKeyError::kChallengeMismatch);
    }
    std::string reason =
        "Confirm payment of " +
        FormatSpendPaymentAmount(*amount, currency, payment.amount_scale) +
        " to " + payment.display_name;
    if (payment.read_from_page) {
      reason +=
          ". Read from this page. No payment provider verified these terms.";
    }
    return reason;
  }
  if (terms[@"payment"]) {
    return base::unexpected(SpendConfirmationKeyError::kChallengeMismatch);
  }
  // Display the exact integer in the engine's wire units without guessing
  // a decimal scale from the currency label.
  return "Confirm spending " + base::NumberToString(*amount) + " minor units (" +
         currency + ")";
}

}  // namespace internal

namespace {

NSData* ApplicationTag(bool allow_device_password) {
  const auto tag =
      allow_device_password ? kPaymentApplicationTag : kApplicationTag;
  return [NSData dataWithBytes:tag.data() length:tag.size()];
}

// Use only the bundle's own app group, never a shared keychain group.
ScopedCFTypeRef<CFStringRef> ApplicationIdentifier() {
  ScopedCFTypeRef<SecTaskRef> task(SecTaskCreateFromSelf(kCFAllocatorDefault));
  if (!task) {
    return {};
  }
  auto id = KeychainV2::GetInstance().TaskCopyValueForEntitlement(
      task.get(), CFSTR("com.apple.application-identifier"), nullptr);
  return ScopedCFTypeRef<CFStringRef>(
      base::apple::CFCast<CFStringRef>(id.get()), base::scoped_policy::RETAIN);
}

LAContext* CreateSpendContext(bool allow_device_password) {
  LAContext* context = [[LAContext alloc] init];
  const LAPolicy policy = allow_device_password
                              ? LAPolicyDeviceOwnerAuthentication
                              : LAPolicyDeviceOwnerAuthenticationWithBiometrics;
  if (![context canEvaluatePolicy:policy error:nullptr] ||
      (!allow_device_password &&
       context.biometryType != LABiometryTypeTouchID)) {
    return nil;
  }
  if (!allow_device_password) {
    context.localizedFallbackTitle = @"";
  }
  context.touchIDAuthenticationAllowableReuseDuration = 0;
  return context;
}

// An ambiguous lookup is a refusal, not permission to make a new key.
base::expected<ScopedCFTypeRef<SecKeyRef>, SpendConfirmationKeyError> FindKey(
    CFStringRef access_group,
    LAContext* context,
    bool allow_device_password) {
  NSDictionary* query = @{
    (__bridge NSString*)kSecClass : (__bridge NSString*)kSecClassKey,
    (__bridge NSString*)
    kSecAttrKeyClass : (__bridge NSString*)kSecAttrKeyClassPrivate,
    (__bridge NSString*)
    kSecAttrKeyType : (__bridge NSString*)kSecAttrKeyTypeECSECPrimeRandom,
    (__bridge NSString*)
    kSecAttrTokenID : (__bridge NSString*)kSecAttrTokenIDSecureEnclave,
    (__bridge NSString*)
    kSecAttrApplicationTag : ApplicationTag(allow_device_password),
    (__bridge NSString*)kSecAttrAccessGroup : (__bridge NSString*)access_group,
    (__bridge NSString*)kSecUseDataProtectionKeychain : @YES,
    (__bridge NSString*)kSecUseAuthenticationContext : context,
    (__bridge NSString*)kSecMatchLimit : (__bridge NSString*)kSecMatchLimitAll,
    (__bridge NSString*)kSecReturnRef : @YES,
  };
  ScopedCFTypeRef<CFTypeRef> result;
  const OSStatus status = KeychainV2::GetInstance().ItemCopyMatching(
      (__bridge CFDictionaryRef)query, result.InitializeInto());
  if (status == errSecItemNotFound) {
    return ScopedCFTypeRef<SecKeyRef>();
  }
  if (status != errSecSuccess) {
    return base::unexpected(SpendConfirmationKeyError::kUnavailable);
  }
  CFArrayRef matches = base::apple::CFCast<CFArrayRef>(result.get());
  if (!matches || CFArrayGetCount(matches) != 1) {
    return base::unexpected(SpendConfirmationKeyError::kKeyChanged);
  }
  SecKeyRef key =
      base::apple::CFCast<SecKeyRef>(CFArrayGetValueAtIndex(matches, 0));
  if (!key) {
    return base::unexpected(SpendConfirmationKeyError::kUnavailable);
  }
  return ScopedCFTypeRef<SecKeyRef>(key, base::scoped_policy::RETAIN);
}

ScopedCFTypeRef<SecAccessControlRef> SpendKeyAccessControl(
    bool allow_device_password) {
  const auto verification = allow_device_password
                                ? kSecAccessControlUserPresence
                                : kSecAccessControlBiometryCurrentSet;
  return ScopedCFTypeRef<SecAccessControlRef>(SecAccessControlCreateWithFlags(
      kCFAllocatorDefault, kSecAttrAccessibleWhenUnlockedThisDeviceOnly,
      kSecAccessControlPrivateKeyUsage | verification, nullptr));
}

ScopedCFTypeRef<SecKeyRef> CreateKey(CFStringRef access_group,
                                     LAContext* context,
                                     bool allow_device_password) {
  auto control = SpendKeyAccessControl(allow_device_password);
  if (!control) {
    return {};
  }
  NSDictionary* attributes = @{
    (__bridge NSString*)kSecUseDataProtectionKeychain : @YES,
    (__bridge NSString*)
    kSecAttrTokenID : (__bridge NSString*)kSecAttrTokenIDSecureEnclave,
    (__bridge NSString*)
    kSecAttrKeyType : (__bridge NSString*)kSecAttrKeyTypeECSECPrimeRandom,
    (__bridge NSString*)kSecAttrKeySizeInBits : @256,
    (__bridge NSString*)kSecAttrAccessGroup : (__bridge NSString*)access_group,
    (__bridge NSString*)kSecPrivateKeyAttrs : @{
      (__bridge NSString*)kSecAttrIsPermanent : @YES,
      (__bridge NSString*)
      kSecAttrApplicationTag : ApplicationTag(allow_device_password),
      (__bridge NSString*)kSecAttrAccessControl : (__bridge id)control.get(),
      (__bridge NSString*)kSecUseAuthenticationContext : context,
    },
  };
  return KeychainV2::GetInstance().KeyCreateRandomKey(
      (__bridge CFDictionaryRef)attributes, nullptr);
}

bool AuthenticatePagePayment(LAContext* context,
                             NSString* reason,
                             base::Time expires_at,
                             base::FunctionRef<bool()> still_current) {
  auto control = SpendKeyAccessControl(/*allow_device_password=*/true);
  const auto remaining = expires_at - base::Time::Now();
  if (!control || !still_current() || !remaining.is_positive()) {
    return false;
  }
  const auto deadline =
      base::TimeTicks::Now() + std::min(remaining, kMaxChallengeLifetime);
  struct AuthenticationReply {
    base::WaitableEvent completed;
    bool accepted = false;
  };
  auto result =
      base::MakeRefCounted<base::RefCountedData<AuthenticationReply>>();
  [context evaluateAccessControl:control.get()
                       operation:LAAccessControlOperationUseKeySign
                 localizedReason:reason
                           reply:^(BOOL success, NSError*) {
                             result->data.accepted = success;
                             result->data.completed.Signal();
                           }];

  // The system reply may arrive after cancellation. Only the waiting worker
  // can use a result, and only while this payment and its source are current.
  for (;;) {
    const auto time_left = deadline - base::TimeTicks::Now();
    if (!still_current() || !time_left.is_positive() ||
        expires_at <= base::Time::Now()) {
      return false;
    }
    if (result->data.completed.TimedWait(
            std::min(time_left, base::Milliseconds(100)))) {
      return result->data.accepted && still_current() &&
             base::TimeTicks::Now() < deadline &&
             base::Time::Now() < expires_at;
    }
  }
}

base::expected<SpendConfirmationPublicKey, SpendConfirmationKeyError> PublicKey(
    SecKeyRef key) {
  auto& keychain = KeychainV2::GetInstance();
  auto public_key = keychain.KeyCopyPublicKey(key);
  if (!public_key) {
    return base::unexpected(SpendConfirmationKeyError::kUnavailable);
  }
  auto encoded =
      keychain.KeyCopyExternalRepresentation(public_key.get(), nullptr);
  if (!encoded) {
    return base::unexpected(SpendConfirmationKeyError::kUnavailable);
  }
  const auto point = base::apple::CFDataToSpan(encoded.get());
  if (point.size() != kP256PointBytes || point.front() != 4) {
    return base::unexpected(SpendConfirmationKeyError::kUnavailable);
  }
  auto p256_key = crypto::keypair::PublicKey::FromEcP256Point(point);
  if (!p256_key) {
    return base::unexpected(SpendConfirmationKeyError::kUnavailable);
  }
  const auto spki = p256_key->ToSubjectPublicKeyInfo();
  return SpendConfirmationPublicKey{
      .id = base::HexEncodeLower(crypto::hash::Sha256(point)),
      .public_key_spki = base::Base64Encode(spki),
  };
}

}  // namespace

base::expected<SpendConfirmationPublicKey, SpendConfirmationKeyError>
EnrollSpendConfirmationKeyForThisMac(bool allow_device_password) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  auto access_group = ApplicationIdentifier();
  LAContext* context = CreateSpendContext(allow_device_password);
  if (!access_group || !context) {
    return base::unexpected(SpendConfirmationKeyError::kUnavailable);
  }
  // Enrollment never signs and must not prompt to read an existing key.
  context.interactionNotAllowed = YES;
  auto key = FindKey(access_group.get(), context, allow_device_password);
  if (!key.has_value()) {
    return base::unexpected(key.error());
  }
  if (!*key) {
    CreateKey(access_group.get(), context, allow_device_password);
    // Re-read to reject a concurrent duplicate. Never silently choose one
    // of two keys or overwrite the existing enrollment.
    key = FindKey(access_group.get(), context, allow_device_password);
    if (!key.has_value()) {
      return base::unexpected(key.error());
    }
    if (!*key) {
      return base::unexpected(SpendConfirmationKeyError::kUnavailable);
    }
  }
  return PublicKey(key->get());
}

base::expected<std::vector<uint8_t>, SpendConfirmationKeyError>
SignSpendConfirmationForThisMac(base::span<const uint8_t> challenge,
                                const SpendConfirmationBinding& binding,
                                base::FunctionRef<bool()> still_current) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::WILL_BLOCK);
  auto authentication_reason =
      internal::SpendConfirmationReason(challenge, binding, base::Time::Now());
  if (!authentication_reason.has_value()) {
    return base::unexpected(authentication_reason.error());
  }
  if (!still_current()) {
    return base::unexpected(SpendConfirmationKeyError::kRefused);
  }
  const bool allow_device_password = binding.payment.has_value();
  const bool page_payment = binding.payment && binding.payment->read_from_page;
  auto access_group = ApplicationIdentifier();
  LAContext* context = CreateSpendContext(allow_device_password);
  if (!access_group || !context) {
    return base::unexpected(SpendConfirmationKeyError::kUnavailable);
  }
  // Each spending gesture uses a fresh context and a native reason.
  NSString* reason = base::SysUTF8ToNSString(*authentication_reason);
  if (!reason.length) {
    return base::unexpected(SpendConfirmationKeyError::kRefused);
  }
  context.localizedReason = reason;
  if (page_payment) {
    if (!AuthenticatePagePayment(context, reason, binding.expires_at,
                                 still_current)) {
      [context invalidate];
      return base::unexpected(SpendConfirmationKeyError::kRefused);
    }
    // The Keychain can use this operation's authenticated context. It cannot
    // start another prompt or fall back if access still requires interaction.
    context.interactionNotAllowed = YES;
  }
  auto key = FindKey(access_group.get(), context, allow_device_password);
  if (!key.has_value()) {
    [context invalidate];
    return base::unexpected(key.error());
  }
  if (!*key) {
    [context invalidate];
    return base::unexpected(SpendConfirmationKeyError::kKeyChanged);
  }
  auto public_key = PublicKey(key->get());
  if (!public_key.has_value() || public_key->id != binding.enrolled_key_id) {
    [context invalidate];
    return base::unexpected(SpendConfirmationKeyError::kKeyChanged);
  }
  if (!still_current() || binding.expires_at <= base::Time::Now()) {
    [context invalidate];
    return base::unexpected(SpendConfirmationKeyError::kRefused);
  }
  NSData* data = [NSData dataWithBytes:challenge.data()
                                length:challenge.size()];
  auto signature = KeychainV2::GetInstance().KeyCreateSignature(
      key->get(), kSecKeyAlgorithmECDSASignatureMessageX962SHA256,
      (__bridge CFDataRef)data, nullptr);
  [context invalidate];
  if (!signature || !still_current()) {
    return base::unexpected(SpendConfirmationKeyError::kRefused);
  }
  if (binding.expires_at <= base::Time::Now()) {
    return base::unexpected(SpendConfirmationKeyError::kChallengeExpired);
  }
  return base::ToVector(base::apple::CFDataToSpan(signature.get()));
}

}  // namespace magican::apps_owner
