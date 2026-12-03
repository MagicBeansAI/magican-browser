// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_SECRET_SERVICE_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_SECRET_SERVICE_LINUX_H_

#include <stddef.h>
#include <stdint.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/time/time.h"
#include "chrome/browser/magican/common/linux_peer_rules.h"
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
// The store is the collection behind the "default" alias: reads, writes and
// deletes all use that one collection, so a read after a successful Store
// sees the stored value, and items in other collections are ignored.
//
// Quiet operations (Read, and Store and Delete without `allow_ui`) never
// unlock and never prompt:
//  - They resolve the unique bus name owning org.freedesktop.secrets and run
//    only when the process bound to that connection (the bus daemon's
//    ProcessFD pidfd; without one, kAuthorizationRequired) is a provider
//    known not to prompt on search or retrieval (QuietProviderAdmitted). Every later call goes to that
//    unique name, so an owner change fails the operation instead of reaching
//    an unchecked provider. Any other provider (KeePassXC can prompt on
//    SearchItems and on GetSecret) gets kAuthorizationRequired before any
//    Secret Service call, and an absent owner is kUnavailable without D-Bus
//    activation.
//  - They read the collection's Locked property first; a locked collection
//    is kAuthorizationRequired with no Unlock and no search.
//  - A read while one of this process's prompts is up is kBusy without any
//    D-Bus call.
// Only AuthorizeRead, and Store and Delete with `allow_ui`, may call Unlock
// and show its prompt. No secret, account or raw D-Bus error text reaches a
// log or an OsFailure detail, and no provider-chosen object path or signal
// reaches a transport log (PrivateSessionBus).
namespace magican::os {

// The per-item byte cap for `service`, or std::nullopt when this process
// may not touch that service at all. The credential owner supplies it (its
// allowlist and size caps live in credential_policy).
using SecretServiceLimit = std::optional<size_t> (*)(std::string_view service);

// What a quiet operation learns about the Secret Service owner's process
// before trusting it not to prompt.
struct SecretServiceProviderFacts {
  // The basename of /proc/<pid>/exe, or std::nullopt when unreadable.
  std::optional<std::string> executable_name;
  // Every component of that path is one only root can change, and the
  // running executable is that very file (device and inode).
  bool executable_trusted = false;
  // Namespaces and environment, as the shared Linux peer check reads them.
  linux_peer::ProcessFacts process;
  // The process behind the connection-bound pidfd still runs after these
  // reads, so they were all about it.
  bool still_running = false;
};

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
  // Tests only: answers method calls in place of the bus.
  PrivateSessionBus::CallHook call_hook;
  // Tests only: what /proc says about the process behind the owner's
  // connection-bound pidfd. Null reads ReadSecretServiceProviderFacts.
  base::RepeatingCallback<SecretServiceProviderFacts(int pidfd)>
      provider_facts;
};

// Reads SecretServiceProviderFacts for the process behind `pidfd`, the
// bus daemon's ProcessFD for the owner's connection (never a pidfd opened
// from a numeric pid). Linux only; blocks on /proc.
SecretServiceProviderFacts ReadSecretServiceProviderFacts(int pidfd);

// Whether a quiet operation may use this owner: an admitted executable name
// (IsQuietSecretServiceProvider), a trusted executable, the browser's mount
// and user namespaces, no loader override (LD_PRELOAD, LD_LIBRARY_PATH,
// LD_AUDIT) and still running. Anything unread or inconclusive is refused,
// and the operation returns kAuthorizationRequired. Pure, unit-tested.
bool QuietProviderAdmitted(const SecretServiceProviderFacts& facts);

// Whether an executable name is a Secret Service provider known to answer
// search, property reads and GetSecret on an unlocked collection without any
// dialog: gnome-keyring-daemon and KDE's ksecretd and kwalletd5/6. A quiet
// operation runs only when QuietProviderAdmitted holds for the owner, and
// every call goes to that owner's unique bus name. Pure, unit-tested.
bool IsQuietSecretServiceProvider(std::string_view executable_name);

// The attributes that name one item: xdg:schema, service and account.
// Pure, unit-tested.
std::map<std::string, std::string> SecretServiceAttributes(
    std::string_view service,
    std::string_view account);

// Quiet reads only.
std::unique_ptr<CredentialStore> CreateSecretServiceStore(
    SecretServiceOptions options);

// `allow_ui` false: Store and Delete are quiet operations. They never call
// Unlock and never show a prompt; a locked store, a needed prompt or a
// provider that is not known to be quiet is kAuthorizationRequired, and a
// locked store is refused before any item changes. AuthorizeRead always may
// unlock and prompt. `missing_ok`: deleting an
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
