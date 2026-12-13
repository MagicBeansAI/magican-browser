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

// Only the packaged avatar uses this fixed endpoint. The generation pins the
// later activation to the row the engine actually created.
WorkspaceMenuCreation CreateWorkspaceFromMenu(const WorkspaceRoster& roster,
                                              std::string body);

struct WorkspaceSignInMigration {
  int status = 0;
  std::string workspace;
  std::string share_with;
  std::string workspace_generation;
  std::string previous_set;
  std::string current_set;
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
