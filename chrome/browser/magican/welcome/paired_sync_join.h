// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_SYNC_JOIN_H_
#define CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_SYNC_JOIN_H_

#include <atomic>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/synchronization/lock.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/sync/magican_sync_key.h"
#include "chrome/browser/magican/welcome/paired_sync_join_plan.h"

class Profile;

namespace magican::edge {
struct EdgeSyncPipeAccess;
}

namespace magican::welcome {

class PairedJoinAttempt;

// Blocking authenticated reads and confirmation over the exact device pipe.
std::optional<base::DictValue> FetchPairedSyncOffer(
    edge::EdgeSyncPipeAccess access,
    std::optional<base::DictValue> offered);
std::optional<base::DictValue> FetchPairedSyncOfferGuarded(
    edge::EdgeSyncPipeAccess access,
    std::optional<base::DictValue> offered,
    scoped_refptr<PairedJoinAttempt> confirmation_attempt);

struct PairedBookmarkTarget {
  std::string sync_id;
  std::string mapping_key;
  std::string directory;
  bool personal;
  base::DictValue pending;
};

// UI thread. Resolve from the native offer and the current local profile map.
std::optional<PairedBookmarkTarget> ResolvePairedBookmarkTarget(
    const Profile& owner,
    const base::DictValue& offer,
    const edge::EdgeSyncPipeAccess& access);

struct VerifiedPairedSyncCode {
  enum class State { kUnavailable, kWrongCode, kVerified };
  State state = State::kUnavailable;
  std::optional<sync::SyncKey> key;
};

// Blocking. The key never leaves this process and is never installed here.
VerifiedPairedSyncCode VerifyPairedSyncCode(edge::EdgeSyncPipeAccess access,
                                            base::DictValue offered,
                                            sync::SyncKey key);

// Blocking. The principal's workspace rows (id, display name, sign-in set)
// for the join picker, marking every Workspace covered by a live paired pipe
// as paired. Fails closed while the engine does not serve the workspace list
// to a joining device.
std::optional<base::ListValue> FetchJoinWorkspaces(
    std::vector<edge::EdgeSyncPipeAccess> accesses);

using PairedWorkspaceEnrollment =
    std::pair<edge::EdgeSyncPipeAccess, base::DictValue>;

// Blocking. Fetches the current confirmed offer for every live paired pipe
// (confirming `confirmed_offer` on its matching pipe first), keeping each
// offer bound to its own pipe, rejecting conflicting set/profile IDs.
std::optional<std::vector<PairedWorkspaceEnrollment>> FetchPairedSyncOffers(
    std::vector<edge::EdgeSyncPipeAccess> accesses,
    std::optional<base::DictValue> confirmed_offer);

// The initiating document retires this exact attempt. Admission and
// retirement are atomic: after admission, cancellation cannot claim unsent.
class PairedJoinAttempt : public base::RefCountedThreadSafe<PairedJoinAttempt> {
 public:
  void SetAdmissionGuard(scoped_refptr<base::SequencedTaskRunner> runner,
                         base::RepeatingCallback<bool()> guard);
  void SetCommitFence(base::RepeatingCallback<bool(base::OnceCallback<bool()>)> fence);
  bool CommitIfCurrent(base::OnceCallback<bool()> commit);
  // Install only before starting the worker; lets tests deterministically
  // pause the timed-out worker and advance the admission clock.
  void SetAdmissionClockForTesting(
      base::RepeatingCallback<base::TimeTicks()> clock,
      base::RepeatingClosure after_wait);
  bool TryAdmit();
  void Retire() {
    base::AutoLock lock(retirement_lock_);
    state_.fetch_or(kRetired);
  }
  bool retired() const { return (state_.load() & kRetired) != 0; }
  bool may_have_written() const { return (state_.load() & kAdmitted) != 0; }

 private:
  bool TryAdmitWithFence();
  bool TryAdmitUnchecked() {
    unsigned current = state_.load();
    do {
      if (current & kRetired)
        return false;
    } while (!state_.compare_exchange_weak(current, current | kAdmitted));
    return true;
  }
  friend class base::RefCountedThreadSafe<PairedJoinAttempt>;
  ~PairedJoinAttempt() = default;
  static constexpr unsigned kRetired = 1;
  static constexpr unsigned kAdmitted = 2;
  std::atomic<unsigned> state_{0};
  base::Lock retirement_lock_;
  base::RepeatingCallback<bool(base::OnceCallback<bool()>)> commit_fence_;
  scoped_refptr<base::SequencedTaskRunner> guard_runner_;
  base::RepeatingCallback<bool()> guard_;
  base::RepeatingCallback<base::TimeTicks()> clock_for_testing_;
  base::RepeatingClosure after_wait_for_testing_;
};

enum class PairedJoinOutcome { kNotSent, kMayHaveWritten, kJoined };

// Blocking. Refuses a corrupt journal or a missing/mismatched pipe. A 404 may
// only be retried with the original id and exact recorded tuple.
using RecoveredPairedPlan =
    std::pair<std::string, std::vector<PairedWorkspaceEnrollment>>;
std::optional<RecoveredPairedPlan> ReconcilePairedJoinJournal(
    const base::FilePath& owner_profile,
    const std::vector<edge::EdgeSyncPipeAccess>& live_pipes,
    const base::ListValue& selected_workspaces,
    const base::DictValue& primary_offer,
    bool verified_code_present,
    scoped_refptr<PairedJoinAttempt> attempt,
    bool allow_replay);

// A partial enrollment is never reported as unsent, even when a subsequent
// pipe was retired before its send boundary.
PairedJoinOutcome JoinPairedMemberships(
    const std::vector<PairedWorkspaceEnrollment>& enrollments,
    const base::ListValue& selected_workspaces,
    const edge::EdgeSyncPipeAccess& primary_access,
    const base::DictValue& primary_offer,
    bool requires_verified_code,
    const base::DictValue& set_modes,
    const base::DictValue& bookmark_choices,
    scoped_refptr<PairedJoinAttempt> attempt,
    std::string* journal_record);

}  // namespace magican::welcome

#endif  // CHROME_BROWSER_MAGICAN_WELCOME_PAIRED_SYNC_JOIN_H_
