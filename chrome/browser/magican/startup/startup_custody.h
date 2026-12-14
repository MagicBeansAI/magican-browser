// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_CUSTODY_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_CUSTODY_H_

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/functional/callback_forward.h"
#include "base/memory/ref_counted.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "base/uuid.h"
#include "chrome/browser/magican/startup/startup_types.h"
#include "url/gurl.h"

namespace base {
class SequencedTaskRunner;
}

namespace magican::credential {
class FetchTransport;
}

namespace magican::startup {

// No credential data is included in these outcomes.
enum class CustodyResult {
  kReady,
  kMissing,
  kRetired,
  kExpired,
  kDenied,
  kFailed,
  kStale
};

struct CustodyOwner {
  base::FilePath path;
  std::string stable_id;
};

CustodyOwner MakeCustodyOwner(const base::FilePath& profile_path);
std::string CustodyAccount(const CustodyOwner& owner, const GURL& engine);

using CustodyRevision = base::RefCountedData<std::atomic<uint64_t>>;
using CustodyLiveness = base::RefCountedData<std::atomic<bool>>;

struct CustodyTicket {
  scoped_refptr<CustodyRevision> revision;
  uint64_t observed = 0;
  scoped_refptr<CustodyLiveness> document;

  bool current() const;
};

// The browser sequence issues one fence and one durable mutation sequence
// per profile. Only explicit login and unconditional retirement advance it.
CustodyTicket BeginCustodyChange(const CustodyOwner& owner);
CustodyTicket ObserveCustody(const CustodyOwner& owner);
scoped_refptr<base::SequencedTaskRunner> CustodyTaskRunner(
    const CustodyOwner& owner);

// Contains a live bearer, so this value is move-only and must stay native.
class CustodySession {
 public:
  CustodySession(GURL engine,
                 base::Uuid record,
                 base::Time expiry,
                 std::string bearer);
  CustodySession(CustodySession&& other) noexcept;
  CustodySession& operator=(CustodySession&& other) = delete;
  ~CustodySession();

  const GURL& engine() const { return engine_; }
  const base::Uuid& record() const { return record_; }
  base::Time expiry() const { return expiry_; }
  std::string_view bearer() const { return bearer_; }

 private:
  GURL engine_;
  base::Uuid record_;
  base::Time expiry_;
  std::string bearer_;
};

// Blocking functions. Durable mutations run on CustodyTaskRunner. The
// transport must be a direct loopback client with redirects disabled.
std::optional<CustodySession> ParseCustodyLogin(const GURL& engine,
                                                std::string_view json,
                                                Scope* scope);
std::optional<Scope> VerifyCustodySession(
    const CustodySession& session,
    credential::FetchTransport& transport);
// Verifies a restored window against the authenticated scope and current
// engine roster, including its sign-in set and generation.
bool VerifyCustodyWorkspaceBinding(const CustodySession& session,
                                   credential::FetchTransport& transport,
                                   const Scope& expected,
                                   std::string_view sign_in_set,
                                   std::string_view generation);
void LogoutCustodySession(const CustodySession& session,
                          credential::FetchTransport& transport);

CustodyResult ActivateCustody(const CustodyOwner& owner,
                              const CustodyTicket& ticket,
                              const CustodySession& session,
                              uint64_t route_revision);
base::expected<CustodySession, CustodyResult> ReadCustody(
    const CustodyOwner& owner,
    const GURL& engine);

// Cleans up an activated login whose document stopped waiting for the reply.
// Runs on the mutation sequence and may only clear that exact record.
void DiscardCustodyRecord(const CustodyOwner& owner, const base::Uuid& record);

using BearerTag = std::array<uint8_t, 32>;
struct CustodyRetirement {
  // kStale means the expected bearer had already been replaced.
  CustodyResult result = CustodyResult::kFailed;
  uint64_t fenced_revision = 0;
  std::optional<CustodySession> previous = std::nullopt;
};
CustodyRetirement RetireCustody(const CustodyOwner& owner,
                                const CustodyTicket& ticket,
                                const std::optional<BearerTag>& expected);

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_CUSTODY_H_
