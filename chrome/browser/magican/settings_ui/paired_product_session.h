// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_UI_PAIRED_PRODUCT_SESSION_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_UI_PAIRED_PRODUCT_SESSION_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "base/containers/flat_set.h"
#include "base/memory/ref_counted.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/magican/edge/edge_service.h"
#include "chrome/browser/magican/startup/startup_custody.h"

namespace magican::settings_ui {

struct PairedProductBinding {
  std::string principal;
  std::string workspace;
  std::string sign_in_set;
  std::string workspace_generation;
  std::string sync_profile;
  uint64_t engine_route_revision;
};

class PairedProductGrant
    : public base::RefCountedThreadSafe<PairedProductGrant> {
 public:
  PairedProductGrant(std::string secret,
                     base::Uuid pairing_revision,
                     base::TimeTicks deadline,
                     base::flat_set<std::string> routes);

  const std::string& secret() const { return secret_; }
  const base::Uuid& pairing_revision() const { return pairing_revision_; }
  base::TimeTicks deadline() const { return deadline_; }
  bool Allows(std::string_view route) const { return routes_.contains(route); }
  bool HasRoutes() const { return !routes_.empty(); }
  base::ListValue ProjectRoutes() const;

 private:
  friend class base::RefCountedThreadSafe<PairedProductGrant>;
  ~PairedProductGrant();

  std::string secret_;
  const base::Uuid pairing_revision_;
  const base::TimeTicks deadline_;
  const base::flat_set<std::string> routes_;
};

struct PairedChatPin {
  edge::EdgeSyncPipeAccess access;
  PairedProductBinding binding;
  base::Uuid window;
  base::Uuid request;
  scoped_refptr<PairedProductGrant> grant;
  scoped_refptr<startup::CustodyLiveness> window_live;
};

enum class PairedProductState {
  kUnavailable,
  kPending,
  kApproved,
  kDenied,
  kRevoked,
  kExpired
};

struct PairedProductExchange {
  PairedProductState state = PairedProductState::kUnavailable;
  base::Uuid request_id{};
  base::TimeTicks deadline{};
  scoped_refptr<PairedProductGrant> grant = nullptr;
};

std::string_view PairedProductStateName(PairedProductState state);
bool SamePairedProductPipe(const edge::EdgeSyncPipeAccess& expected,
                           const edge::EdgeSyncPipeAccess& current);

// These blocking calls use only the verified device pipe. They never accept
// an origin, path or credential from a packaged page.
PairedProductExchange PreparePairedProductSession(
    const edge::EdgeSyncPipeAccess& access,
    const PairedProductBinding& binding,
    const base::Uuid& window,
    const startup::CustodyLiveness& live,
    bool chat_write);

PairedProductExchange CheckPairedProductSession(
    const edge::EdgeSyncPipeAccess& access,
    const PairedProductBinding& binding,
    const base::Uuid& window,
    const base::Uuid& request_id,
    scoped_refptr<PairedProductGrant> previous_grant,
    base::TimeTicks approval_deadline,
    const startup::CustodyLiveness& live);

// Reads accept a compiled operation and its exact selector only. Cursor pages
// are independent bounded requests, each authorized by the current device pipe.
std::optional<base::DictValue> ReadPairedProduct(
    const edge::EdgeSyncPipeAccess& access,
    const PairedProductBinding& binding,
    const base::Uuid& window,
    const base::Uuid& request_id,
    const PairedProductGrant& grant,
    const startup::CustodyLiveness& live,
    std::string_view operation,
    base::DictValue input,
    const startup::CustodyLiveness* document = nullptr);

std::optional<base::DictValue> CreatePairedConversation(
    const edge::EdgeSyncPipeAccess& access,
    const PairedProductBinding& binding,
    const base::Uuid& window,
    const base::Uuid& request_id,
    const PairedProductGrant& grant,
    const startup::CustodyLiveness& live,
    const base::Uuid& operation_id);

std::optional<base::DictValue> ReadPairedProductEvents(
    const edge::EdgeSyncPipeAccess& access,
    const PairedProductBinding& binding,
    const base::Uuid& window,
    const base::Uuid& request_id,
    const PairedProductGrant& grant,
    const startup::CustodyLiveness& live,
    base::DictValue selector,
    std::optional<std::string> after,
    const startup::CustodyLiveness* document = nullptr);

// Posts an exact-turn request through the write-approved native window. The
// capability and receipt remain browser-owned.
std::optional<base::DictValue> PairedChatAttachment(
    const PairedChatPin& pin,
    const startup::CustodyLiveness& source,
    std::string_view session,
    const base::Uuid& turn,
    const base::Uuid& upload,
    base::DictValue operation);

base::DictValue PairedChatSendRefused(std::string_view session,
                                      const base::Uuid& turn,
                                      std::string_view reason);

// A missing result means the caller cannot establish the send outcome.
std::optional<base::DictValue> EnqueuePairedChat(
    const PairedChatPin& pin,
    const startup::CustodyLiveness& source,
    std::string_view session,
    const base::Uuid& turn,
    std::string text,
    base::ListValue receipts);

}  // namespace magican::settings_ui

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_UI_PAIRED_PRODUCT_SESSION_H_
