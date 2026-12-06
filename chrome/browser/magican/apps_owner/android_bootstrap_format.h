// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_BOOTSTRAP_FORMAT_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_BOOTSTRAP_FORMAT_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

namespace magican::apps_owner {

struct AndroidOwnerHighWater;
struct DesktopIdentityMetadata;

inline constexpr std::string_view kAndroidBootstrapSocketSchema =
    "magician.android-apps-owner.bootstrap-socket.v1";

struct AndroidBootstrapNonce {
  std::string nonce;
  int64_t issued_at_ms;
  int64_t expires_at_ms;

  bool operator==(const AndroidBootstrapNonce&) const = default;
  std::string Encode() const;
  std::string Digest() const;
};

struct AndroidBootstrapRequest {
  AndroidBootstrapNonce bootstrap;
  std::string key_id;
  std::string public_key_hex;
  std::string fingerprint;
  std::string approval_digest;

  std::string Encode() const;
  std::string Challenge() const;
};

struct VerifiedAndroidBootstrapCompletion {
  std::string host_digest;
  std::string attestation_digest;
  int64_t signed_at_ms;
};

struct AndroidBootstrapRebind {
  std::string json;
  std::string digest;
  std::string display_digest;
  std::string fingerprint;
  uint64_t generation;
  std::optional<std::string> latest_receipt_digest;
};

AndroidBootstrapRebind MakeAndroidBootstrapRebind(
    const AndroidBootstrapNonce& nonce,
    const DesktopIdentityMetadata& identity,
    std::string_view previous_status_digest,
    const AndroidOwnerHighWater& high_water);
std::optional<AndroidBootstrapRebind> VerifyAndroidBootstrapRebind(
    std::string_view json,
    const AndroidBootstrapNonce& nonce,
    const DesktopIdentityMetadata& identity,
    const AndroidOwnerHighWater& high_water,
    bool finalized_replay = false);

// A spent nonce always needs its retained completion, even after expiry.
bool CanExpireUnspentAndroidBootstrap(const AndroidBootstrapNonce& nonce,
                                      bool has_retained_completion,
                                      int64_t now_ms);

std::string AndroidMissingBootstrapDigest(
    const DesktopIdentityMetadata& identity,
    const AndroidOwnerHighWater& high_water);

std::optional<AndroidBootstrapNonce> DecodeAndroidBootstrapNonce(
    std::string_view json,
    int64_t now_ms);
std::optional<AndroidBootstrapRequest> DecodeAndroidBootstrapRequest(
    std::string_view json,
    const DesktopIdentityMetadata& identity,
    int64_t now_ms);

// Retained completion is verified at the original attestation time. A fresh
// attestation still requires unexpired native approval at its point of use.
std::optional<VerifiedAndroidBootstrapCompletion>
VerifyAndroidBootstrapCompletion(const AndroidBootstrapRequest& request,
                                 std::string_view completion,
                                 const DesktopIdentityMetadata& identity,
                                 int64_t now_ms);
std::optional<std::string> VerifyAndroidBootstrapFinalized(
    std::string_view status,
    const AndroidBootstrapRequest& request,
    const VerifiedAndroidBootstrapCompletion& completion,
    int64_t now_ms);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_BOOTSTRAP_FORMAT_H_
