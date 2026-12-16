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
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/startup/startup_types.h"

namespace magican::startup {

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
};

struct WorkspaceQueueResult {
  std::string stage = "checking";
  std::string receipt_id = {};
};

using WorkspaceQueueTransport =
    base::RepeatingCallback<std::optional<credential::InboundHttp>(
        std::string_view method,
        std::string_view path,
        std::string body,
        base::RepeatingCallback<bool()>)>;

class CustodySession;
std::optional<credential::InboundHttp> SendWorkspaceQueueHttp(
    const CustodySession& child,
    const Scope& scope,
    std::string_view method,
    std::string_view path,
    std::string body,
    base::RepeatingCallback<bool()> admit);
WorkspaceQueueResult RunWorkspaceQueueClaim(
    WorkspaceQueueTransport transport,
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
