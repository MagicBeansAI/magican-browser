// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_SECRET_SERVICE_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_SECRET_SERVICE_LINUX_H_

#include <stddef.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/time/time.h"
#include "chrome/browser/magican/os/credential_store.h"
#include "chrome/browser/magican/os/credential_store_mutation.h"
#include "chrome/browser/magican/os/linux/private_bus_linux.h"

// The Linux CredentialStore and CredentialStoreMutation: the freedesktop
// Secret Service (org.freedesktop.secrets) over D-Bus, with no libsecret
// (P7-linux L3, plans/work/out/design-C1impl-p7-linux.md §1). The method
// signatures follow os_crypt's FreedesktopSecretKeyProvider. Linux with
// use_dbus only. Every call blocks: run it on a MayBlock worker that allows
// base sync primitives, never on the UI thread.
//
// Quiet reads never unlock. A locked item is kAuthorizationRequired with no
// Unlock call, and a read while one of this process's prompts is up is
// kBusy without any D-Bus call. Only AuthorizeRead, and Store and Delete
// with `allow_ui`, may call Unlock and show its prompt. No secret, account
// or raw D-Bus error reaches a log or an OsFailure detail.
namespace magican::os {

// The per-item byte cap for `service`, or std::nullopt when this process
// may not touch that service at all. The credential owner supplies it (its
// allowlist and size caps live in credential_policy).
using SecretServiceLimit = std::optional<size_t> (*)(std::string_view service);

struct SecretServiceOptions {
  SecretServiceOptions();
  SecretServiceOptions(const SecretServiceOptions&);
  SecretServiceOptions& operator=(const SecretServiceOptions&);
  ~SecretServiceOptions();

  // Required. A null limit admits nothing.
  SecretServiceLimit limit = nullptr;
  // How long a prompt may wait for the user before it is dismissed.
  base::TimeDelta prompt_timeout = base::Minutes(5);
  // Tests only: the bus each operation connects to. Runs on the bus
  // sequence. Null is the user's session bus.
  PrivateSessionBus::BusFactory bus_factory;
};

// The attributes that name one item: xdg:schema, service and account.
// Pure, unit-tested.
std::map<std::string, std::string> SecretServiceAttributes(
    std::string_view service,
    std::string_view account);

// Quiet reads only.
std::unique_ptr<CredentialStore> CreateSecretServiceStore(
    SecretServiceOptions options);

// `allow_ui` false: Store and Delete return kAuthorizationRequired instead
// of prompting. AuthorizeRead always may prompt. `missing_ok`: deleting an
// absent item succeeds.
std::unique_ptr<CredentialStoreMutation> CreateSecretServiceMutation(
    SecretServiceOptions options,
    bool allow_ui,
    bool missing_ok = false);

// Held while one of this process's Secret Service prompts is up. Quiet
// reads observe it and return kBusy. Nested and concurrent prompts count.
class ScopedSecretServicePrompt {
 public:
  ScopedSecretServicePrompt();
  ScopedSecretServicePrompt(const ScopedSecretServicePrompt&) = delete;
  ScopedSecretServicePrompt& operator=(const ScopedSecretServicePrompt&) =
      delete;
  ~ScopedSecretServicePrompt();
};

bool SecretServicePromptInFlight();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_SECRET_SERVICE_LINUX_H_
