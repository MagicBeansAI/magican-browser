// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/spend_confirmation_key_mac.h"

#import <Foundation/Foundation.h>
#import <LocalAuthentication/LocalAuthentication.h>
#import <Security/Security.h>

#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/base64.h"
#include "base/containers/to_vector.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/sys_string_conversions.h"
#include "base/threading/scoped_blocking_call.h"
#include "crypto/apple/keychain_v2.h"
#include "crypto/hash.h"
#include "crypto/keypair.h"

namespace magican::apps_owner {
namespace {

using base::apple::ScopedCFTypeRef;
using crypto::apple::KeychainV2;

constexpr char kApplicationTag[] = "browser.magican.spend-confirmation.v1";
constexpr size_t kP256PointBytes = 65;
constexpr size_t kMaxChallengeBytes = 4096;

NSData* ApplicationTag() {
  return [NSData dataWithBytes:kApplicationTag
                        length:sizeof(kApplicationTag) - 1];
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

LAContext* CreateTouchIdContext() {
  LAContext* context = [[LAContext alloc] init];
  if (![context
          canEvaluatePolicy:LAPolicyDeviceOwnerAuthenticationWithBiometrics
                      error:nullptr] ||
      context.biometryType != LABiometryTypeTouchID) {
    return nil;
  }
  context.localizedFallbackTitle = @"";
  context.touchIDAuthenticationAllowableReuseDuration = 0;
  return context;
}

// An ambiguous lookup is a refusal, not permission to make a new key.
base::expected<ScopedCFTypeRef<SecKeyRef>, SpendConfirmationKeyError> FindKey(
    CFStringRef access_group,
    LAContext* context) {
  NSDictionary* query = @{
    (__bridge NSString*)kSecClass : (__bridge NSString*)kSecClassKey,
    (__bridge NSString*)
    kSecAttrKeyClass : (__bridge NSString*)kSecAttrKeyClassPrivate,
    (__bridge NSString*)
    kSecAttrKeyType : (__bridge NSString*)kSecAttrKeyTypeECSECPrimeRandom,
    (__bridge NSString*)
    kSecAttrTokenID : (__bridge NSString*)kSecAttrTokenIDSecureEnclave,
    (__bridge NSString*)kSecAttrApplicationTag : ApplicationTag(),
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

ScopedCFTypeRef<SecKeyRef> CreateKey(CFStringRef access_group,
                                     LAContext* context) {
  ScopedCFTypeRef<SecAccessControlRef> control(SecAccessControlCreateWithFlags(
      kCFAllocatorDefault, kSecAttrAccessibleWhenUnlockedThisDeviceOnly,
      kSecAccessControlPrivateKeyUsage | kSecAccessControlBiometryCurrentSet,
      nullptr));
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
      (__bridge NSString*)kSecAttrApplicationTag : ApplicationTag(),
      (__bridge NSString*)kSecAttrAccessControl : (__bridge id)control.get(),
      (__bridge NSString*)kSecUseAuthenticationContext : context,
    },
  };
  return KeychainV2::GetInstance().KeyCreateRandomKey(
      (__bridge CFDictionaryRef)attributes, nullptr);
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
EnrollSpendConfirmationKeyForThisMac() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  auto access_group = ApplicationIdentifier();
  LAContext* context = CreateTouchIdContext();
  if (!access_group || !context) {
    return base::unexpected(SpendConfirmationKeyError::kUnavailable);
  }
  // Enrollment never signs and must not prompt to read an existing key.
  context.interactionNotAllowed = YES;
  auto key = FindKey(access_group.get(), context);
  if (!key.has_value()) {
    return base::unexpected(key.error());
  }
  if (!*key) {
    CreateKey(access_group.get(), context);
    // Re-read to reject a concurrent duplicate. Never silently choose one
    // of two keys or overwrite the existing enrollment.
    key = FindKey(access_group.get(), context);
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
SignSpendConfirmationForThisMac(std::string_view enrolled_key_id,
                                base::span<const uint8_t> challenge,
                                std::string_view authentication_reason,
                                base::Time expires_at) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::WILL_BLOCK);
  if (challenge.empty() || challenge.size() > kMaxChallengeBytes ||
      authentication_reason.empty() || expires_at <= base::Time::Now()) {
    return base::unexpected(SpendConfirmationKeyError::kChallengeExpired);
  }
  auto access_group = ApplicationIdentifier();
  LAContext* context = CreateTouchIdContext();
  if (!access_group || !context) {
    return base::unexpected(SpendConfirmationKeyError::kUnavailable);
  }
  // Each spending gesture uses a fresh context and a native reason.
  NSString* reason = base::SysUTF8ToNSString(authentication_reason);
  if (!reason.length) {
    return base::unexpected(SpendConfirmationKeyError::kRefused);
  }
  context.localizedReason = reason;
  auto key = FindKey(access_group.get(), context);
  if (!key.has_value()) {
    return base::unexpected(key.error());
  }
  if (!*key) {
    return base::unexpected(SpendConfirmationKeyError::kKeyChanged);
  }
  auto public_key = PublicKey(key->get());
  if (!public_key.has_value() || public_key->id != enrolled_key_id) {
    return base::unexpected(SpendConfirmationKeyError::kKeyChanged);
  }
  NSData* data = [NSData dataWithBytes:challenge.data()
                                length:challenge.size()];
  auto signature = KeychainV2::GetInstance().KeyCreateSignature(
      key->get(), kSecKeyAlgorithmECDSASignatureMessageX962SHA256,
      (__bridge CFDataRef)data, nullptr);
  [context invalidate];
  if (!signature) {
    return base::unexpected(SpendConfirmationKeyError::kRefused);
  }
  if (expires_at <= base::Time::Now()) {
    return base::unexpected(SpendConfirmationKeyError::kChallengeExpired);
  }
  return base::ToVector(base::apple::CFDataToSpan(signature.get()));
}

}  // namespace magican::apps_owner
