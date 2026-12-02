// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <sys/socket.h>
#include <sys/un.h>

#include <string>
#include <utility>

#include "base/apple/foundation_util.h"
#include "base/apple/osstatus_logging.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/logging.h"
#include "base/mac/process_requirement.h"
#include "base/strings/sys_string_conversions.h"
#include "chrome/browser/magican/automation/peer_verifier.h"

namespace magican::automation {

namespace {

using base::apple::ScopedCFTypeRef;

// The signing identifier of the process behind `token`. Read from the same
// audit token the requirement was checked against, so it is the identifier
// of the process that was validated, not of a reused pid.
std::optional<std::string> SigningIdentifier(const audit_token_t& token) {
  ScopedCFTypeRef<CFDataRef> token_data(
      CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(&token),
                   sizeof(audit_token_t)));
  ScopedCFTypeRef<CFMutableDictionaryRef> attributes(
      CFDictionaryCreateMutable(nullptr, 1, &kCFTypeDictionaryKeyCallBacks,
                                &kCFTypeDictionaryValueCallBacks));
  CFDictionarySetValue(attributes.get(), kSecGuestAttributeAudit,
                       token_data.get());
  ScopedCFTypeRef<SecCodeRef> code;
  OSStatus status = SecCodeCopyGuestWithAttributes(
      nullptr, attributes.get(), kSecCSDefaultFlags, code.InitializeInto());
  if (status != errSecSuccess) {
    OSSTATUS_LOG(WARNING, status) << "SecCodeCopyGuestWithAttributes";
    return std::nullopt;
  }
  ScopedCFTypeRef<CFDictionaryRef> info;
  status = SecCodeCopySigningInformation(code.get(), kSecCSSigningInformation,
                                         info.InitializeInto());
  if (status != errSecSuccess) {
    OSSTATUS_LOG(WARNING, status) << "SecCodeCopySigningInformation";
    return std::nullopt;
  }
  CFStringRef identifier = base::apple::GetValueFromDictionary<CFStringRef>(
      info.get(), kSecCodeInfoIdentifier);
  if (!identifier) {
    return std::nullopt;
  }
  return base::SysCFStringRefToUTF8(identifier);
}

class SignedPeerVerifier : public PeerVerifier {
 public:
  explicit SignedPeerVerifier(base::mac::ProcessRequirement requirement)
      : requirement_(std::move(requirement)) {}

  std::optional<PeerIdentity> Check(int fd) const override {
    audit_token_t token = {};
    socklen_t length = sizeof(token);
    if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERTOKEN, &token, &length) != 0 ||
        length != sizeof(token)) {
      PLOG(WARNING) << "magican automation: no peer audit token";
      return std::nullopt;
    }
    // Validates the running peer and its binary on disk against our Team ID
    // and the admitted identifiers.
    if (!requirement_.ValidateProcess(token)) {
      LOG(WARNING) << "magican automation: refused a peer whose signature "
                      "is not ours";
      return std::nullopt;
    }
    std::optional<std::string> identifier = SigningIdentifier(token);
    if (!identifier) {
      return std::nullopt;
    }
    return PeerIdentity::Verified(std::move(*identifier));
  }

 private:
  const base::mac::ProcessRequirement requirement_;
};

}  // namespace

std::unique_ptr<PeerVerifier> CreateSignedPeerVerifier() {
  std::optional<base::mac::ProcessRequirement> requirement =
      base::mac::ProcessRequirement::Builder()
          .IdentifierIsOneOf(AdmittedSigningIdentifiers())
          .SignedWithSameIdentity()
          .Build();
  // An unsigned or ad-hoc signed browser has no Team ID to compare with, and
  // ProcessRequirement then admits every process
  // (process_requirement.cc:425-433, ValidateProcess returns true when no
  // validation is required). Fail closed instead.
  if (!requirement || !requirement->AsSecRequirement()) {
    return nullptr;
  }
  return std::make_unique<SignedPeerVerifier>(std::move(*requirement));
}

}  // namespace magican::automation
