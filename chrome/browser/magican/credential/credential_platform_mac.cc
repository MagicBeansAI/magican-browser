// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// The neutral credential factories on macOS (P7-linux L4): each forwards to
// the macOS name in credential_mac.h, which keeps its behaviour and callers.

#include "chrome/browser/magican/credential/credential_platform.h"

#include "chrome/browser/magican/credential/credential_mac.h"

namespace magican::credential {

std::unique_ptr<SessionSource> CreateSessionSource() {
  return CreateLoginKeychain();
}

std::unique_ptr<FetchTransport> CreateFetchTransport() {
  return CreateUrlSessionTransport();
}

std::unique_ptr<FetchTransport> CreateFetchTransport(bool direct) {
  return CreateUrlSessionTransport(direct);
}

std::unique_ptr<FetchTransport> CreateDirectLoopbackFetchTransport() {
  return CreateDirectLoopbackUrlSessionTransport();
}

std::unique_ptr<FetchTransport> CreateFetchTransportForAssist() {
  return CreateUrlSessionTransportForAssist();
}

std::unique_ptr<TccStatusSource> CreatePermissionStatusSource() {
  return CreateMacTccStatus();
}

base::expected<std::optional<std::string>, std::string> CopyStoredSecret(
    std::string_view service,
    std::string_view account,
    bool allow_ui) {
  return CopyGenericPassword(service, account, allow_ui);
}

bool StoreSecret(std::string_view service,
                 std::string_view account,
                 std::string_view secret,
                 bool allow_ui) {
  return StoreGenericPassword(service, account, secret, allow_ui);
}

bool DeleteSecret(std::string_view service,
                  std::string_view account,
                  bool allow_ui,
                  bool missing_ok) {
  return DeleteGenericPassword(service, account, allow_ui, missing_ok);
}

}  // namespace magican::credential
