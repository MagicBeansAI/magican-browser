// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_WORKSPACE_SESSION_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_WORKSPACE_SESSION_H_

#include <stdint.h>

#include <atomic>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/memory/ref_counted.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "base/unguessable_token.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/startup/startup_custody.h"
#include "chrome/browser/magican/startup/startup_queue.h"

class BrowserWindowInterface;

namespace content {
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace magican::em {
class EmProfileService;
}

namespace magican::startup {

class WorkspaceShellSocket;

struct WorkspaceRow {
  std::string id;
  std::string label;
  std::string sign_in_set;
  uint32_t color_rgb;
  std::string generation;
  std::optional<std::string> sync_profile_id = std::nullopt;

  bool operator==(const WorkspaceRow&) const = default;
};

// Uses the current Workspace binding from the authenticated owner-status
// response and the roster's pin, when present. The caller validates the
// returned sync ID's syntax before staging it.
std::optional<std::string> FreshSetRecoveryProfile(
    const WorkspaceRow& workspace,
    const base::DictValue& owner_status);

struct WorkspaceRoster {
  CustodyOwner login_owner;
  CustodyTicket ticket;
  GURL engine;
  uint64_t route_revision;
  Scope login_scope;
  std::vector<WorkspaceRow> rows;
  base::Time login_expiry;
};

// Blocking, native-only. Neither result exposes a bearer to the caller's UI.
std::optional<WorkspaceRoster> ReadWorkspaceRoster(CustodyOwner login_owner,
                                                   CustodyTicket ticket);
// Checks the in-process custody and engine route epochs without reading disk.
bool IsWorkspaceRosterEpochCurrent(const WorkspaceRoster& roster);
// Also re-reads the configured engine route. Blocking.
bool IsWorkspaceRosterCurrent(const WorkspaceRoster& roster);

enum class WorkspaceRestoreReadError {
  kRefused,
  kEngineUnreachable,
};

// Blocking. A restore can retry only a read that reached the transport with
// valid local custody, on the same engine route it originally observed.
base::expected<WorkspaceRoster, WorkspaceRestoreReadError>
ReadWorkspaceRosterForRestore(CustodyOwner login_owner,
                              CustodyTicket ticket,
                              std::optional<uint64_t> route_revision);
struct WorkspaceMenuCreation {
  int status = 0;
  std::string generation;
};

struct WorkspaceTrashRow {
  WorkspaceRow workspace;
  std::string trashed_at;
  std::string purge_after;
  std::optional<std::string> sign_in_set_transferred_to;
};

struct WorkspaceMenuRestore {
  int status = 0;
  std::string generation;
};

// The engine's receipt for `POST /workspaces/{id}/sign-in-set/detach`. The
// generation is the workspace's created_at, which a detach never changes.
struct DetachedSignInSet {
  std::string workspace;
  std::string generation;
  std::string previous_sign_in_set;
  std::string sign_in_set;

  bool operator==(const DetachedSignInSet&) const = default;
};

// status is 0 when the engine was not reached or local custody refused, so the
// caller may retry with the same request id.
struct WorkspaceMenuDetach {
  int status = 0;
  std::optional<DetachedSignInSet> receipt;
};

// Parses a 200 detach reply: exactly the four receipt strings, the new set
// different from the previous one. Pure, for unit tests.
std::optional<DetachedSignInSet> ParseDetachedSignInSet(std::string_view body);

// True when `row` is the same workspace as `before` (id and generation) now on
// the receipt's new set, and `before` was on the receipt's previous set. A
// window still bound to `before` is stale after the detach. Pure.
bool IsDetachedWorkspaceRow(const WorkspaceRow& before,
                            const WorkspaceRow& row,
                            const DetachedSignInSet& receipt);

// True when `receipt` answers a detach of the window bound to `binding`: same
// workspace and generation, moved off the binding's set onto another. Pure.
bool IsReceiptForDetach(const WorkspaceRow& binding,
                        const DetachedSignInSet& receipt);

// The general guard every workspace-menu action uses: `row` is still exactly
// the window's binding (id, generation and set). Pure.
bool IsBoundWorkspaceRow(const WorkspaceRow& binding, const WorkspaceRow& row);

// The detach the person confirmed in a workspace window's menu: the request id
// sent to the engine and the window's own row when it was sent.
struct AuthorizedWorkspaceDetach {
  std::string request_id;
  WorkspaceRow binding;

  bool operator==(const AuthorizedWorkspaceDetach&) const = default;
};

// True only for an exact retry of `authorized`: the same request id, workspace,
// generation and previous set. Anything else takes the general guard. Pure.
bool IsAuthorizedDetachRetry(const AuthorizedWorkspaceDetach& authorized,
                             std::string_view request_id,
                             std::string_view workspace,
                             std::string_view generation,
                             std::string_view sign_in_set);

// The detach-only roster guard: the same workspace and generation as the
// binding, on the binding's set or, once the engine committed, on another one.
// The engine returns the stored receipt only for the same request id and
// previous set, and refuses anything else. Pure.
bool IsDetachRecoveryRow(const AuthorizedWorkspaceDetach& authorized,
                         const WorkspaceRow& row);

enum class WorkspaceDetachOutcome {
  // Status 0, 5xx or a malformed receipt: the engine may have committed.
  kNoReceipt,
  // 400, 404 or 409: the engine refused; the window is simply stale.
  kRefused,
  // A valid receipt, but no window is open on the new set yet.
  kReopenFailed,
  // A window is open on the new set.
  kReopened,
};

// UI sequence. At most one unresolved confirmed detach per workspace window
// session key (and so per live binding), kept until a replacement window on
// the new set is confirmed or the engine refuses that exact request, so an
// exact retry after a lost response or a failed reopen can still fetch the
// receipt. A later confirmation never replaces it.
class WorkspaceDetachLedger {
 public:
  WorkspaceDetachLedger();
  WorkspaceDetachLedger(const WorkspaceDetachLedger&) = delete;
  WorkspaceDetachLedger& operator=(const WorkspaceDetachLedger&) = delete;
  ~WorkspaceDetachLedger();

  // Starts an engine round trip for `window` and returns the request to send.
  // With nothing recorded, `request` is recorded and returned. While the
  // recorded request is still running, or was recorded for another binding,
  // returns nullopt: the caller must not send anything. Otherwise the
  // recorded (unresolved) request is returned unchanged, whatever id
  // `request` carries, so a later confirmation replays the earlier one and
  // can never discard its receipt.
  std::optional<AuthorizedWorkspaceDetach> Authorize(
      const base::UnguessableToken& window,
      AuthorizedWorkspaceDetach request);
  // The request for `window`, only while it is still bound to `binding`.
  std::optional<AuthorizedWorkspaceDetach> Find(
      const base::UnguessableToken& window,
      const WorkspaceRow& binding) const;
  // Ends the round trip of exactly `request_id`; an outcome for any other id
  // changes nothing. The request is forgotten on kReopened or kRefused and
  // kept (no longer running) otherwise. Returns true only for kReopened of
  // the recorded request.
  bool Settle(const base::UnguessableToken& window,
              std::string_view request_id,
              WorkspaceDetachOutcome outcome);
  void Forget(const base::UnguessableToken& window);

 private:
  struct Entry {
    AuthorizedWorkspaceDetach request;
    bool running = false;
  };
  std::map<base::UnguessableToken, Entry> requests_;
};

// Only the packaged avatar uses these fixed endpoints. The generation pins the
// later activation to the row the engine actually created or restored.
WorkspaceMenuCreation CreateWorkspaceFromMenu(const WorkspaceRoster& roster,
                                              std::string body);
std::optional<std::vector<WorkspaceTrashRow>> ReadWorkspaceTrashFromMenu(
    const WorkspaceRoster& roster);
WorkspaceMenuRestore RestoreWorkspaceFromMenu(const WorkspaceRoster& roster,
                                              std::string workspace_id,
                                              std::string expected_generation);
// Blocking. Sends the detach with the caller's request id; an exact retry gets
// the same receipt from the engine even after the set changed. The expected
// generation and set come from the row the person saw before the gesture.
WorkspaceMenuDetach DetachWorkspaceSignInsFromMenu(
    const WorkspaceRoster& roster,
    std::string workspace_id,
    std::string request_id,
    std::string expected_generation,
    std::string expected_sign_in_set);

struct WorkspaceSignInMigration {
  int status = 0;
  std::string workspace;
  std::string share_with;
  std::string workspace_generation;
  std::string previous_set;
  std::string current_set;
  std::string destination_generation;
  std::string purge_after;
};

bool WorkspaceSignInConfirmationMatchesRows(const WorkspaceRoster& roster,
                                            std::string_view workspace_id,
                                            std::string_view share_with,
                                            std::string_view body);

// Confirms the exact source/destination rows and returns their durable migration.
WorkspaceSignInMigration ShareWorkspaceSignIns(const WorkspaceRoster& roster,
                                               std::string_view workspace_id,
                                               std::string_view share_with,
                                               std::string body);
std::vector<WorkspaceSignInMigration> ReadWorkspaceSignInMigrations(
    const WorkspaceRoster& roster);
// Requires the engine's committed source and destination rows and generations.
bool WorkspaceSignInMigrationMatchesRows(
    const WorkspaceRoster& roster,
    const WorkspaceSignInMigration& migration);

// UI sequence. This is an invalidation only. Observers re-read their own
// authenticated roster and never apply metadata from the notifying document.
using WorkspaceMetadataObserver =
    base::RepeatingCallback<void(const base::FilePath&, std::string_view)>;
base::CallbackListSubscription ObserveWorkspaceMetadata(
    WorkspaceMetadataObserver observer);
void NotifyWorkspaceMetadataChanged(const base::FilePath& login_profile_path,
                                    std::string_view workspace);

enum class MacSpendOutcome { kRefused, kCommitted, kUnconfirmed };
using ConfirmMacPaymentReview =
    base::FunctionRef<bool(const std::string& amount,
                           const std::string& payee,
                           bool read_from_page)>;

// Uses the exact verified Personal profile grant. Non-checkout payments
// require the browser-owned amount/payee review.
// Blocking; the engine peer is authenticated before receiving the bearer.
MacSpendOutcome ConfirmPersonalSpendWithTouchId(
    const CustodyOwner& owner,
    const CustodyTicket& ticket,
    const Scope& scope,
    const BearerTag& tag,
    uint64_t route_revision,
    std::string_view approval_id,
    base::FunctionRef<bool()> document_current,
    ConfirmMacPaymentReview confirm_review);

// The Personal serving-owner approval reads an exact native login. Decision
// parameters have already passed the native Sync document's comparison gate.
std::optional<credential::InboundHttp> RequestPersonalPairedProductApproval(
    const CustodyOwner& owner,
    const CustodyTicket& ticket,
    const Scope& scope,
    const BearerTag& tag,
    uint64_t route_revision,
    const GURL& engine,
    std::string_view request_id,
    std::string_view decision,
    base::FunctionRef<bool()> document_current);

// The Personal source uses the exact native owner's current login.
std::optional<credential::InboundHttp> RequestPersonalTapeBranch(
    const CustodyOwner& owner,
    const CustodyTicket& ticket,
    const Scope& scope,
    const BearerTag& tag,
    uint64_t route_revision,
    std::string_view execution,
    std::string_view observation,
    std::string body);

class WorkspaceWindowSession
    : public base::RefCountedThreadSafe<WorkspaceWindowSession> {
 public:
  WorkspaceWindowSession(WorkspaceRoster roster,
                         WorkspaceRow workspace,
                         CustodySession session);

  const WorkspaceRoster& roster() const { return roster_; }
  const WorkspaceRow& workspace() const { return workspace_; }
  bool current() const;
  base::Time expiry() const { return session_.expiry(); }

  // Blocking. The native owns the target and replaces all caller credentials.
  std::optional<credential::InboundHttp> Request(
      std::string_view method,
      std::string_view path,
      std::string body,
      const CustodyLiveness* source = nullptr) const;
  std::optional<credential::InboundHttp> RequestStartupQueue(
      std::string_view method,
      std::string_view path,
      std::string body,
      base::RepeatingCallback<bool()> document_current) const;
  void RetireStartupQueueTransport();
  WorkspaceQueueAccess StartupQueueAccess() const;

  std::unique_ptr<WorkspaceShellSocket> OpenShellSocket(
      std::string_view cursor) const;

  std::optional<credential::InboundHttp> RequestTapeBranch(
      uint64_t route_revision,
      std::string_view execution,
      std::string_view observation,
      std::string body,
      const CustodyLiveness& source) const;

  // Fixed serving-owner routes with a fresh check of the bound Workspace.
  std::optional<credential::InboundHttp> RequestPairedProductApproval(
      std::string_view request_id,
      std::string_view decision,
      base::FunctionRef<bool()> document_current) const;

  // Worker-only, after an explicit click in the same verified workspace
  // document. Only the signed local engine sends the terms and challenge.
  MacSpendOutcome ConfirmSpendWithTouchId(
      std::string_view approval_id,
      base::FunctionRef<bool()> document_current,
      ConfirmMacPaymentReview confirm_review) const;

 private:
  friend class base::RefCountedThreadSafe<WorkspaceWindowSession>;
  // Native Everyday Magic uses the pinned window grant for its existing
  // fixed loopback stream and moment routes. It never returns a credential.
  friend class magican::em::EmProfileService;
  ~WorkspaceWindowSession();

  const WorkspaceRoster roster_;
  const WorkspaceRow workspace_;
  CustodySession session_;
  std::atomic<bool> startup_queue_live_{true};
};

struct PrincipalThemePreference {
  std::string theme;
  bool saved;
  std::optional<std::string> look;
};

// Blocking, on the profile's native custody sequence. Only the verified
// owner at the configured local engine can read or update this record.
std::optional<PrincipalThemePreference> RequestPrincipalTheme(
    CustodyOwner owner,
    CustodyTicket ticket,
    uint64_t route_revision,
    std::optional<std::string> theme);

// Fixed This-page reads, on a blocking sequence and within the caller's page
// lease. An untagged Personal window supplies its authenticated default roster.
base::DictValue ReadPageMemoryForAddress(
    const WorkspaceRoster& roster,
    const WorkspaceWindowSession* session,
    base::DictValue address,
    base::TimeTicks expiry,
    const CustodyLiveness& liveness,
    bool include_note_count);

// Fixed, read-only browser-sync lookup for an untagged Personal window.
std::optional<credential::InboundHttp> ReadPersonalWorkspaceSyncStatus(
    const WorkspaceRoster& roster);

// Fixed, read-only preview lookup for an untagged Personal window. The native
// login must still own this exact roster and engine.
std::optional<credential::InboundHttp> ReadPersonalPreviewListener(
    const WorkspaceRoster& roster,
    const GURL& endpoint);

// Project the selected workspace's own Macs for the Circle sheet.
std::optional<base::ListValue> ProjectCircleInstallRows(
    const base::DictValue& roster,
    const Scope& scope);

// Display-only registry rows. Configured destinations confer no authority.
base::ListValue ProjectCircleEngineRows(const base::ListValue& machines);

// Fixed read-only Circle endpoints for this workspace menu. The snapshot
// carries the verified roster scope; it carries no session credential.
std::optional<base::DictValue> ReadCircleFromWorkspaceMenu(
    const WorkspaceRoster& roster,
    scoped_refptr<WorkspaceWindowSession> session);

struct CircleForgetTarget {
  std::string device_id;
  std::string generation;
  std::string label;
  std::optional<double> last_seen_ms;
};

std::optional<CircleForgetTarget> ReadCircleForgetTarget(
    const WorkspaceRoster& roster,
    scoped_refptr<WorkspaceWindowSession> session,
    std::string_view device_id,
    std::string_view generation);

enum class CircleForgetResult { kForgotten, kChanged, kUnconfirmed };
CircleForgetResult ForgetCircleDevice(
    const WorkspaceRoster& roster,
    scoped_refptr<WorkspaceWindowSession> session,
    const CircleForgetTarget& target,
    const CustodyLiveness& document_live,
    base::TimeTicks deadline);

// Ask the current engine to exchange a pending Circle request for its fixed
// viewer.
std::optional<GURL> LaunchCircleWheel(
    const WorkspaceRoster& roster,
    scoped_refptr<WorkspaceWindowSession> session,
    std::string body);

struct CircleHandoffTarget {
  std::string request_id;
  std::string execution_id;
  std::string peer_device_id;

  bool operator==(const CircleHandoffTarget&) const = default;
};

struct CircleHandoffInvitation {
  std::string id;
  base::TimeTicks expires_at;
};

// Owner-session operations for the native Circle Send control. The invitation
// id is private to the native menu and is never sent back to the renderer.
std::optional<base::ListValue> ReadCircleHandoffDesktops(
    const WorkspaceRoster& roster,
    WorkspaceWindowSession* session,
    const CustodyLiveness& document_live);
std::optional<CircleHandoffInvitation> SendCircleHandoffInvitation(
    const WorkspaceRoster& roster,
    WorkspaceWindowSession* session,
    const CustodyLiveness& document_live,
    const CircleHandoffTarget& target);
std::optional<std::string> ReadCircleHandoffInviteState(
    const WorkspaceRoster& roster,
    WorkspaceWindowSession* session,
    const CustodyLiveness& document_live,
    const CircleHandoffTarget& target,
    const CircleHandoffInvitation& invite);

scoped_refptr<WorkspaceWindowSession> MintWorkspaceWindowSession(
    WorkspaceRoster roster,
    std::string_view workspace_id);

// UI sequence. A native window stores its own key after issuing a session.
// The key is never cloned or stored with session restore hints.
base::UnguessableToken RegisterWorkspaceWindowSession(
    const base::FilePath& profile_path,
    scoped_refptr<WorkspaceWindowSession> credential);
void ForgetWorkspaceWindowSession(const base::UnguessableToken& key);

scoped_refptr<WorkspaceWindowSession> WorkspaceSessionForWindow(
    const BrowserWindowInterface& browser);
bool RequiresWorkspaceWindowSession(const BrowserWindowInterface& browser);

// Browser-owned WebViews register before navigation. An ordinary tab at the
// same URL cannot obtain their owning window from this registration.
void RegisterWorkspaceHostedView(content::WebContents& contents,
                                 BrowserWindowInterface& browser);
void UnregisterWorkspaceHostedView(content::WebContents& contents);
// Observe the current registration only. Detach and replacement notify
// synchronously, before a new owner is registered.
base::CallbackListSubscription ObserveWorkspaceHostedViewRetirement(
    content::WebContents& contents,
    base::RepeatingClosure on_retired);
BrowserWindowInterface* WorkspaceHostedViewOwner(
    content::RenderFrameHost& frame);

// The native authority a long-lived native hold binds to: the bound
// workspace window session's roster scope plus the exact credential behind
// it (the session object, or the profile startup session's authority grant).
// This is the identity the composer's LiveFeedAuthority resolves, exposed so
// a capture can freeze it at hold start and require the same authority —
// scope and credential, not just the scope labels — when the hold's draft is
// later offered.
struct WindowScopeAuthority {
  Scope scope;
  std::string grant;
  scoped_refptr<WorkspaceWindowSession> workspace_session;

  bool operator==(const WindowScopeAuthority&) const = default;
};

std::optional<WindowScopeAuthority> LiveWindowScope(
    const BrowserWindowInterface& browser);

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_WORKSPACE_SESSION_H_
