// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// The Linux credential platform (P7-linux L4): the login-keychain
// equivalents over the Secret Service (L3), the SimpleURLLoader fetch
// transport, and the permission words. The Edge provider over these is the
// shared credential_edge_provider.cc.

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/time/time.h"
#include "base/types/expected.h"
#include "build/config/linux/dbus/buildflags.h"
#include "chrome/browser/magican/credential/credential_fetch_loader.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/os/credential_store.h"
#include "chrome/browser/magican/os/credential_store_mutation.h"
#include "chrome/browser/magican/os/os_capability.h"

#if BUILDFLAG(USE_DBUS)
#include "chrome/browser/magican/os/linux/secret_service_linux.h"
#endif

namespace magican::credential {

namespace {

constexpr base::TimeDelta kFetchBudget = base::Seconds(20);
constexpr base::TimeDelta kAssistFetchBudget = base::Minutes(3);
constexpr char kStoreUnavailable[] =
    "The desktop credential store is unavailable";
constexpr char kAuthorizationCancelled[] =
    "The desktop credential authorization was cancelled";

#if BUILDFLAG(USE_DBUS)
os::SecretServiceOptions StoreOptions() {
  os::SecretServiceOptions options;
  options.limit = &StoredSecretLimit;
  return options;
}

std::unique_ptr<os::CredentialStore> QuietStore() {
  return os::CreateSecretServiceStore(StoreOptions());
}

std::unique_ptr<os::CredentialStoreMutation> Mutation(bool allow_ui,
                                                      bool missing_ok) {
  return os::CreateSecretServiceMutation(StoreOptions(), allow_ui,
                                         missing_ok);
}
#else
// A build without D-Bus has no Secret Service. The seam's defaults report
// kUnsupported for every call, which the broker sees as an unavailable
// store.
std::unique_ptr<os::CredentialStore> QuietStore() {
  return std::make_unique<os::CredentialStore>();
}

std::unique_ptr<os::CredentialStoreMutation> Mutation(bool /*allow_ui*/,
                                                      bool /*missing_ok*/) {
  return std::make_unique<os::CredentialStoreMutation>();
}
#endif  // BUILDFLAG(USE_DBUS)

// The broker's words for the adapter's codes. The broker treats
// kAuthorizationRequired and kKeychainBusy specially, as on macOS.
std::string ErrorWord(const os::OsFailure& failure) {
  switch (failure.code) {
    case os::OsError::kAuthorizationRequired:
      return kAuthorizationRequired;
    case os::OsError::kBusy:
      return kKeychainBusy;
    case os::OsError::kPermissionDenied:
      return kAuthorizationCancelled;
    case os::OsError::kUnsupported:
    case os::OsError::kUnavailable:
    case os::OsError::kInvalidArgument:
    case os::OsError::kFailed:
      return kStoreUnavailable;
  }
  return kStoreUnavailable;
}

// The broker's session source, as credential_mac.mm's LoginKeychain: only
// the engine-session and setup-admin items, only an origin-derived 64-hex
// account. Edge, the macOS identity and the Android owner anchor are not
// brokered reads.
class SecretServiceSessionSource : public SessionSource {
 public:
  base::expected<std::optional<std::string>, std::string> Read(
      std::string_view service,
      std::string_view account) override {
    if (!Brokered(service, account)) {
      return base::unexpected(std::string(kStoreUnavailable));
    }
    // Background brokered reads never prompt.
    return CopyStoredSecret(service, account, /*allow_ui=*/false);
  }

  base::expected<std::optional<std::string>, std::string> Authorize(
      std::string_view service,
      std::string_view account) override {
    // One explicit Settings read of one broker item. It may unlock the
    // collection through one Secret Service prompt. Fetch never calls this.
    if (!Brokered(service, account)) {
      return base::unexpected(std::string(kStoreUnavailable));
    }
    return CopyStoredSecret(service, account, /*allow_ui=*/true);
  }

 private:
  static bool Brokered(std::string_view service, std::string_view account) {
    return (service == kEngineSessionService ||
            service == kSetupAdminService) &&
           IsKeychainAccount(account);
  }
};

// P7-linux L6 brings the Linux PermissionStatus. Until then every word is
// "unknown", which callers already treat as not granted. Linux has no Full
// Disk Access, so that row stays "unknown" for good.
class LinuxPermissionStatusSource : public TccStatusSource {
 public:
  TccStatuses Read() override { return TccStatuses(); }
};

}  // namespace

std::unique_ptr<SessionSource> CreateSessionSource() {
  return std::make_unique<SecretServiceSessionSource>();
}

std::unique_ptr<FetchTransport> CreateFetchTransport() {
  return CreateUrlLoaderFetchTransport(kFetchBudget);
}

std::unique_ptr<FetchTransport> CreateFetchTransport(bool /*direct*/) {
  // The system network context bypasses the proxy for loopback already.
  return CreateUrlLoaderFetchTransport(kFetchBudget);
}

std::unique_ptr<FetchTransport> CreateDirectLoopbackFetchTransport() {
  return CreateUrlLoaderFetchTransport(kFetchBudget);
}

std::unique_ptr<FetchTransport> CreateFetchTransportForAssist() {
  return CreateUrlLoaderFetchTransport(kAssistFetchBudget);
}

std::unique_ptr<TccStatusSource> CreatePermissionStatusSource() {
  return std::make_unique<LinuxPermissionStatusSource>();
}

base::expected<std::optional<std::string>, std::string> CopyStoredSecret(
    std::string_view service,
    std::string_view account,
    bool allow_ui) {
  os::OsResult<std::optional<std::string>> result =
      allow_ui ? Mutation(/*allow_ui=*/true, /*missing_ok=*/false)
                     ->AuthorizeRead(service, account)
               : QuietStore()->Read(service, account);
  if (!result.has_value()) {
    return base::unexpected(ErrorWord(result.error()));
  }
  return std::move(*result);
}

bool StoreSecret(std::string_view service,
                 std::string_view account,
                 std::string_view secret,
                 bool allow_ui) {
  return Mutation(allow_ui, /*missing_ok=*/false)
      ->Store(service, account, secret)
      .has_value();
}

bool DeleteSecret(std::string_view service,
                  std::string_view account,
                  bool allow_ui,
                  bool missing_ok) {
  return Mutation(allow_ui, missing_ok)->Delete(service, account).has_value();
}

}  // namespace magican::credential
