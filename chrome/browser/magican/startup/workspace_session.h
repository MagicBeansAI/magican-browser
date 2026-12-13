// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_WORKSPACE_SESSION_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_WORKSPACE_SESSION_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/memory/ref_counted.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "base/unguessable_token.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/startup/startup_custody.h"

class BrowserWindowInterface;

namespace magican::startup {

struct WorkspaceRow {
  std::string id;
  std::string label;
  std::string sign_in_set;
  uint32_t color_rgb;
  std::string generation;

  bool operator==(const WorkspaceRow&) const = default;
};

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

// Only the packaged avatar uses these fixed endpoints. The generation pins the
// later activation to the row the engine actually created or restored.
WorkspaceMenuCreation CreateWorkspaceFromMenu(const WorkspaceRoster& roster,
                                              std::string body);
std::optional<std::vector<WorkspaceTrashRow>> ReadWorkspaceTrashFromMenu(
    const WorkspaceRoster& roster);
WorkspaceMenuRestore RestoreWorkspaceFromMenu(
    const WorkspaceRoster& roster,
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

// UI sequence. This is an invalidation only. Observers re-read their own
// authenticated roster and never apply metadata from the notifying document.
using WorkspaceMetadataObserver =
    base::RepeatingCallback<void(const base::FilePath&, std::string_view)>;
base::CallbackListSubscription ObserveWorkspaceMetadata(
    WorkspaceMetadataObserver observer);
void NotifyWorkspaceMetadataChanged(const base::FilePath& login_profile_path,
                                    std::string_view workspace);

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
  std::optional<credential::InboundHttp> Request(std::string_view method,
                                                 std::string_view path,
                                                 std::string body) const;

 private:
  friend class base::RefCountedThreadSafe<WorkspaceWindowSession>;
  ~WorkspaceWindowSession();

  const WorkspaceRoster roster_;
  const WorkspaceRow workspace_;
  CustodySession session_;
};

// Fixed count-only Notes read. Untagged windows pass the authenticated
// default roster. Workspace windows use only their own bound session.
std::optional<int> ReadGlancePageNoteCount(
    const WorkspaceRoster& roster,
    scoped_refptr<WorkspaceWindowSession> session,
    std::string_view url,
    std::string_view canonical_url,
    std::string_view og_url);

// Fixed read-only Circle endpoints for this workspace menu.
std::optional<base::DictValue> ReadCircleFromWorkspaceMenu(
    const WorkspaceRoster& roster,
    scoped_refptr<WorkspaceWindowSession> session);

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

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_WORKSPACE_SESSION_H_
