// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_QUEUE_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_QUEUE_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/synchronization/lock.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/startup/startup_types.h"

namespace magican::startup {

using WorkspaceQueueTransport =
    base::RepeatingCallback<std::optional<credential::InboundHttp>(
        std::string_view method,
        std::string_view path,
        std::string body,
        base::RepeatingCallback<bool()>)>;

struct WorkspaceQueueAccess {
  WorkspaceQueueTransport probe;
  base::RepeatingCallback<WorkspaceQueueTransport(
      base::RepeatingCallback<bool()>)>
      mint;
};

struct WorkspaceQueueChild {
  std::string boot;
  WorkspaceQueueTransport transport;
};

// A row pins the issuer of its note. The window separately caches a child
// for newly queued work on the currently observed engine boot.
class WorkspaceQueueChildPin
    : public base::RefCountedThreadSafe<WorkspaceQueueChildPin> {
 public:
  WorkspaceQueueChildPin() = default;
  std::optional<WorkspaceQueueChild> Read() const;
  void Store(std::optional<WorkspaceQueueChild> child);
  WorkspaceQueueChild SetIfEmpty(WorkspaceQueueChild child);
  std::optional<WorkspaceQueueChild> ReplaceIf(
      const WorkspaceQueueChild& expected,
      WorkspaceQueueChild child);

 private:
  friend class base::RefCountedThreadSafe<WorkspaceQueueChildPin>;
  ~WorkspaceQueueChildPin() = default;
  mutable base::Lock lock_;
  std::optional<WorkspaceQueueChild> child_ GUARDED_BY(lock_);
};

// One in-memory row. The browser process drops the queue on quit.
// `text` never leaves the browser on read(). The page claim carries
// `source` only after a queued claim is posted.
struct StartupQueueRow {
  std::string id;
  std::string kind;
  std::string dev_project_id;
  // The active Composer admitted this Dev intent before a Feed could claim it.
  bool from_floor = false;
  std::string text;
  std::string authority;
  std::optional<Scope> scope;
  uint64_t sequence = 0;
  std::string stage;
  std::optional<int64_t> navigation_id;
  int64_t created_navigation = 0;
  std::string lease;
  // A receipt may be checked by a later Feed without changing the original
  // Dev source allowed to submit the request.
  std::optional<int64_t> dev_lease_navigation_id;
  std::string source;
  std::string page_json;
  // Engine approvalProof for this row. A retry sends this same token,
  // and a post copies it into `lease`.
  std::string approval_proof;
  // An unconfirmed cancel stays visibly pending and can only retry cancel.
  bool workspace_cancel_pending = false;
  // A Connect proof may authorize provider work once the renderer receives it.
  bool workspace_connect_handed_off = false;
  scoped_refptr<WorkspaceQueueChildPin> workspace_child;
};

// `kReady` is a checking lease. `kPost` still has to be sent. `kNone`
// is a null claim. A navigation change before send is `kNone` and does
// not record `retiredNavigationId`.
enum class QueueClaimSend {
  kNone,
  kPost,
  kReady,
  // Dev dispatch uses the scoped VibeDev receipt and Build routes.
  kDirectDev,
  kWorkspace,
};

struct WorkspaceQueueClaim {
  Scope scope;
  std::string request_id;
  std::string kind;
  std::string lease;
  std::string source = {};
  std::string intent = {};
  std::string document_json = {};
  int64_t source_navigation = 0;
  int64_t current_navigation = 0;
  bool checking = false;
  scoped_refptr<WorkspaceQueueChildPin> child;
  scoped_refptr<WorkspaceQueueChildPin> latest_child;
};

struct WorkspaceQueueResult {
  std::string stage = "checking";
  std::string receipt_id = {};
  bool release_child = false;
};

struct WorkspaceQueueCancel {
  WorkspaceQueueTransport transport;
  // A note-only Connect reservation is safe to discard locally. Its engine
  // note can still be retired on the issuing child when it is reachable.
  bool note_only_connect = false;
};

class CustodySession;
std::optional<credential::InboundHttp> SendWorkspaceQueueHttp(
    const CustodySession& child,
    const Scope& scope,
    std::string_view method,
    std::string_view path,
    std::string body,
    base::RepeatingCallback<bool()> admit);
WorkspaceQueueResult RunWorkspaceQueueClaim(
    WorkspaceQueueAccess access,
    base::RepeatingCallback<bool()> document_current,
    WorkspaceQueueClaim claim);
bool RetireWorkspaceQueueNavigation(const WorkspaceQueueTransport& transport,
                                    int64_t navigation);
bool CancelWorkspaceQueueRequest(const WorkspaceQueueTransport& transport,
                                 std::string request_id);

struct QueueClaimDecision {
  QueueClaimSend send = QueueClaimSend::kNone;
  std::string page_json;
  std::string wire_json;
  int64_t navigation_id = 0;
  std::optional<WorkspaceQueueClaim> workspace_claim;
};

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_QUEUE_H_
