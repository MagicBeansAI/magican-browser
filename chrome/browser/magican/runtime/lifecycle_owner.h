// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_OWNER_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_OWNER_H_

#include <stddef.h>
#include <sys/mount.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_request.h"

namespace magican::runtime {

// The operator-set marker that hands the runtime lifecycle (LaunchAgent,
// container, relay, setup, uninstall) to the browser. No code writes it.
// <support>/run/runtime-lifecycle.owner, one line `browser`.
inline constexpr char kLifecycleOwnerMarker[] = "runtime-lifecycle.owner";

// What every state-changing command answers when the marker does not name
// the browser (D3), from the service and the setup steps alike. With the
// Desktop retired there is no other owner left to name, so the sentence
// states the browser's own rule.
inline constexpr char kNotOwnerText[] =
    "Magican Browser does not manage this Mac's Magician runtime";

// True for `browser`, optionally followed by one LF or CRLF. Nothing else.
bool MarkerNamesBrowser(std::string_view contents);

// Reads the marker under `support_dir`. False unless `run` is a directory and
// the marker a regular file, both owned by this user without group or other
// write, neither reached through a symlink, neither on a volume that ignores
// ownership, and the marker names the browser. Blocking.
bool BrowserOwnsRuntimeLifecycle(
    const base::FilePath& support_dir,
    base::FunctionRef<int(int, struct statfs*)> stat_volume = &fstatfs);

// One container host relay per user (self r1 m3): the relaying browser
// holds an exclusive flock on host-relay.lock in the private run directory.
// Another browser process of the same user (a second instance with its own
// --user-data-dir, or a test browser) finds it held and does not relay.
inline constexpr char kHostRelayLock[] = "host-relay.lock";

enum class RunLockResult {
  kTaken,
  // Another process holds the lock.
  kHeldElsewhere,
  // The run directory or the lock file failed a check, or flock failed.
  kRefused,
};

// What flock(LOCK_EX | LOCK_NB) answered: its result and errno.
RunLockResult RunLockResultFor(int flock_result, int flock_errno);

// The relay runs only in the owner (D3) that holds the lock.
bool ShouldRelay(bool browser_owns_lifecycle, RunLockResult lock);

// Opens the lock under `run_path`, creating it 0600, with the owner
// marker's checks: `run` and the lock owned by this user without group or
// other write, neither a symlink, neither on a volume that ignores
// ownership, and the lock a regular file. Then takes an exclusive
// non-blocking flock. On kTaken, `*lock` holds it until it is closed. The fd
// is close-on-exec, so no child inherits the lock. Blocking.
RunLockResult TakeHostRelayLock(
    const base::FilePath& run_path,
    base::ScopedFD* lock,
    base::FunctionRef<int(int, struct statfs*)> stat_volume = &fstatfs);

// One runtime mutation at a time per user (X1 r1 I3; D2, design §3): every
// command that changes the runtime (start, stop and restart, free_ports,
// apply_setup_selection, approve_setup, activate_onboarding,
// restart_with_new_config, uninstall and save_environment_value) holds an
// exclusive flock on runtime-lifecycle.lock in the private run directory for
// its whole run, health waits included, on top of the service's process-local
// busy flag. A second browser process of the same user finds it held and
// answers kBusyText, so two instances with their own --user-data-dir cannot
// interleave their launchctl or container commands.
//
// The lease and the relay lock are independent: the relay lock is held by
// one browser process for as long as it relays, the lease by whichever
// process runs a mutation, for that mutation only. Neither waits for the
// other, so they cannot deadlock, and a mutation in a browser that does not
// relay is still serialized against one in the browser that does. The relay
// lock, and the lease for a mutation, are taken only when the owner marker
// names the browser. The one exception is the env-file sweep without a
// mutation (SweepContainerEnvFilesIfLeaseFree: at startup and its scheduled
// retries), which takes the lease briefly whoever the marker names, only
// when a leftover exists (self r2 n8, X1 r2 I3).
inline constexpr char kRuntimeLifecycleLease[] = "runtime-lifecycle.lock";

// TakeHostRelayLock's checks and flock, for the lease. On kTaken, `*lease`
// holds it until it is closed. Blocking.
RunLockResult TakeRuntimeLifecycleLease(
    const base::FilePath& run_path,
    base::ScopedFD* lease,
    base::FunctionRef<int(int, struct statfs*)> stat_volume = &fstatfs);

enum class MutationAdmission {
  kRun,
  // The owner marker does not name the browser.
  kNotOwner,
  // Another browser process holds the lease.
  kBusy,
  // The lease failed a check, or flock failed. Fails closed.
  kRefused,
};

// A mutation runs only in the owner (D3) that holds the lease.
MutationAdmission DecideMutation(bool browser_owns_lifecycle,
                                 RunLockResult lease);

// What a mutation answers when it is refused because the lease is held
// elsewhere: by a mutation in another browser process of this user, or
// briefly by the env-file sweep's retry (SweepContainerEnvFilesIfLeaseFree).
// The service's own busy guard (one mutation at a time in this process)
// answers it too. Fixed text (C1, 2 Dec 12:25).
inline constexpr char kBusyText[] = "Magican is busy, try again in a moment";

// What a mutation answers when the lease check failed (kRefused).
inline constexpr char kLeaseRefusedText[] =
    "The runtime lifecycle lock is unavailable";

// The page's text for a mutation that is not admitted: kNotOwnerText,
// kBusyText or kLeaseRefusedText. Empty for kRun.
std::string_view MutationRefusalText(MutationAdmission admission);

// The active host gateway owner's per-launch token (X1 r1 I1), which the
// container relay presents as x-magician-host-token. The owner writes it to
// <runtime root>/run/host-gateway.token once its listener has bound: the
// browser's PublishGatewayTokens (token_files.cc on wt/x1-edge-e2e
// 997ab34c6d) or Desktop's publish_host_token (host_gateway_auth.rs:225-256
// at a29635e6b). The runtime root is runtime_root_dir() (RuntimeRootDir).
inline constexpr char kHostGatewayTokenFile[] = "host-gateway.token";
inline constexpr size_t kHostGatewayTokenLength = 64;

// 64 hex digits, as both owners write it.
bool IsHostGatewayToken(std::string_view token);

// Reads the token with Desktop's read_browser_token checks
// (host_gateway_auth.rs:124-160,197-205): the root and `run` on volumes that
// enforce ownership, `run` owned by this user without group or other write
// and not a symlink, the token a regular file owned by this user, mode
// exactly 0600, not a symlink, and 64 hex digits. Read on every request, as
// Desktop does, so a restarted owner's new token is used. nullopt
// otherwise. Never logged. Blocking.
std::optional<std::string> ReadHostGatewayToken(
    const base::FilePath& runtime_root,
    base::FunctionRef<int(int, struct statfs*)> stat_volume = &fstatfs);

// Verify the selected engine's launch and enrollment state on its checked
// socket before sending credentials. A verified closed localhost result
// retains its listener for HTTP login. A missing legacy proof only permits
// HTTP login to a literal selected address.
base::expected<credential::LocalEnrollmentResult, std::string>
SignInOverSetupSocket(const base::FilePath& runtime_root,
                      std::string_view origin,
                      std::string_view login_json,
                      bool verified_container = false);

struct MacSpendFrameReply {
  std::string launch;
  base::DictValue body;
};

// Uses only the canonical owner-protected enrollment socket. The native
// caller supplies live signature and custody checks. Neither the bearer nor
// the typed request is sent until both pass on the opened connection.
std::optional<MacSpendFrameReply> ExchangeMacSpendFrame(
    std::string_view origin,
    std::string_view bearer,
    base::DictValue operation,
    std::optional<std::string_view> expected_launch,
    base::FunctionRef<bool(int)> verify_peer,
    base::FunctionRef<bool()> current,
    std::optional<int> payment_review_version = std::nullopt);

// Direct path for isolated tests. Production selects its run directory once.
base::expected<credential::LocalEnrollmentResult, std::string>
SignInOverSetupSocketAt(const base::FilePath& runtime_root,
                        const base::FilePath& run_path,
                        std::string_view origin,
                        std::string_view login_json,
                        bool verified_container = false);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_OWNER_H_
