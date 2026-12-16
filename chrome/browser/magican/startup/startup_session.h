// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_SESSION_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_SESSION_H_

#include <stdint.h>

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/sequence_checker.h"
#include "base/unguessable_token.h"
#include "chrome/browser/magican/startup/startup_queue.h"
#include "chrome/browser/magican/startup/startup_store.h"
#include "chrome/browser/magican/startup/startup_types.h"

namespace magican::startup {

// One browser process. Display grants and the process nonce stay in memory.
// The renderer receives an opaque display handle, not the process nonce.
// Disk is metadata plus ciphertext and is never startup authority.
// `store` and `cipher` outlive the session. UI thread.
class StartupSession {
 public:
  using Listener =
      base::RepeatingCallback<void(uintptr_t profile_key, bool auth_lost)>;

  StartupSession(StartupStore* store,
                 StartupCipher* cipher,
                 std::string installation_id,
                 std::array<uint8_t, 32> process_nonce);
  StartupSession(const StartupSession&) = delete;
  StartupSession& operator=(const StartupSession&) = delete;
  ~StartupSession();

  void SetInstallationId(std::string installation_id);
  // Loads metadata for `stable_id`. A reused profile address does not inherit
  // the previous grant.
  void Touch(uintptr_t profile_key, std::string_view stable_id);
  void ForgetProfile(uintptr_t profile_key);
  // Stores only a hash of `bearer`, then wipes the buffer.
  void NoteBearer(uintptr_t profile_key, std::string bearer);
  // Grant-exchange completion only. A mismatched attempt_id is dropped.
  void NoteBearerTag(uintptr_t profile_key,
                     std::array<uint8_t, 32> tag,
                     uint64_t attempt_id);
  void SetMode(uintptr_t profile_key, DisplayMode mode);
  void SetRecovery(uintptr_t profile_key,
                   RecoveryState state,
                   std::string generation);

  // Validates the envelope for this process nonce and the current epoch.
  // `observed_publish_generation` is the generation captured when the
  // exchange started. A late completion after sign-out or scope change
  // fails and does not publish.
  bool AcceptGrant(uintptr_t profile_key,
                   const GrantEnvelope& grant,
                   uint64_t observed_publish_generation,
                   base::Time now);

  // Parses an authenticated envelope. Wire `key_id` must already equal
  // the qualified browser cipher. A mismatch is `kRejected` and does not
  // retire. A different session generation, engine key id, or install id
  // retires the profile and does not publish that body. `{"grant": null}`
  // is `kWithheld` and is not a retry.
  enum class GrantConsumeResult { kPublished, kRejected, kRetired, kWithheld };
  GrantConsumeResult ConsumeAuthenticatedGrant(
      uintptr_t profile_key,
      const GrantEnvelope& grant,
      uint64_t observed_publish_generation,
      base::Time now);
  GrantConsumeResult CompleteOfflineGrant(uintptr_t profile_key,
                                          uint64_t observed_publish_generation,
                                          std::string_view response_json,
                                          base::Time now);

  struct OfflineGrantAttempt {
    bool ready = false;
    uint64_t observed_publish_generation = 0;
    std::string body;
  };
  OfflineGrantAttempt PrepareOfflineGrantAttempt(uintptr_t profile_key);
  // Production default is on. The setter is a test opt-out, not the gate.
  // The loopback post sends `x-magican-feed-first: 3` only while this is
  // true. Issuance still needs the engine default and that header.
  void SetOfflineGrantsForTesting(bool enabled);
  bool offline_grants_enabled() const;
  bool TryStartExchange(uintptr_t profile_key);
  bool TryStartWorkspaceParentExchange(uintptr_t profile_key);
  void FinishExchange(uintptr_t profile_key);
  // Clears the in-flight bit only when `attempt_id` is still current.
  void FinishExchangeAttempt(uintptr_t profile_key, uint64_t attempt_id);
  uint64_t exchange_attempt_id(uintptr_t profile_key) const;

  enum class GrantFetchEffect { kNone, kStartCold };
  // Applies one grant-snapshot result. Does not read credential storage.
  // `kStartCold` asks the caller for one cold exchange.
  GrantFetchEffect CompleteGrantFetch(
      uintptr_t profile_key,
      uint64_t attempt_id,
      uint64_t observed_publish_generation,
      std::optional<int> status,
      std::string body,
      std::optional<std::array<uint8_t, 32>> bearer_tag,
      base::Time now,
      const std::optional<Scope>& required_scope = std::nullopt);

  struct ExchangeTicket {
    bool started = false;
    uint64_t attempt_id = 0;
    uint64_t observed_publish_generation = 0;
    std::string body;
  };
  ExchangeTicket BeginRevalidate(uintptr_t profile_key, int64_t navigation_id);

  struct RetirePost {
    bool started = false;
    uint64_t retire_post_id = 0;
    std::string body;
  };
  RetirePost BeginRetirePost(uintptr_t profile_key);
  void CompleteRetireFetch(uintptr_t profile_key,
                           uint64_t retire_post_id,
                           std::optional<int> status);

  struct FeedAttachPlan {
    bool retire = false;
    bool cold = false;
    bool revalidate = false;
  };
  // Arms the probe when the navigation changed. A pending retire does not
  // fall through into a cold exchange or a revalidate.
  FeedAttachPlan OnFeedAttach(uintptr_t profile_key, int64_t navigation_id);
  void NoteRetiredNavigation(uintptr_t profile_key, int64_t navigation_id);
  // The process session posts retireAuthority. Tests leave this off.
  void EnableProcessRetireDelivery();

  bool AllowsSaved(const StartupDocument& document,
                   bool allow_dev,
                   std::string_view authority,
                   std::string_view revision,
                   base::Time now);
  // True once per process, for the first eligible visible New Tab.
  bool ClaimLaunch(const StartupDocument& document, bool allow_dev);
  bool Retry(const StartupDocument& document,
             bool allow_dev,
             std::string_view generation);
  bool SignOut(const StartupDocument& document, bool allow_dev);
  bool RetireCredential(const StartupDocument& document,
                        bool allow_dev,
                        std::string_view expected_bearer);
  // Browser-side transitions. They do not require a renderer document.
  bool ChangeScope(uintptr_t profile_key, std::optional<Scope> scope);
  // Authority of the live grant (`v1:<process nonce>:<epoch>`), or nullopt
  // when the grant is missing, expired, or no longer bound to this process.
  // A restored scope record without that grant is not authority.
  std::optional<std::string> SessionAuthority(uintptr_t profile_key) const;
  // The live grant's scope. Missing, unreadable, invalid, or a restored
  // record with no current grant is nullopt. This does not load a key.
  std::optional<Scope> VerifiedScope(uintptr_t profile_key) const;
  // Native-only proof for a worker that must read the same login before
  // asking the engine for an independent Workspace session.
  std::optional<std::array<uint8_t, 32>> VerifiedSessionBearerTag(
      uintptr_t profile_key) const;
  // Checks a native credential against the live grant without exposing the
  // grant's bearer tag or accepting the tag of an unfinished exchange.
  bool MatchesSessionBearerTag(uintptr_t profile_key,
                               const std::array<uint8_t, 32>& tag) const;
  // Native-only peer identity for Welcome Finish, reconciliation and the
  // returning profile's completion anchor.
  struct WelcomeProfileProof {
    std::string profile_nonce;
    std::string process_nonce;
    uint64_t browser_epoch;
    uint64_t route_revision;
    base::Time expiry;
    std::array<uint8_t, 32> bearer_tag;
    bool operator==(const WelcomeProfileProof&) const = default;
  };
  std::optional<WelcomeProfileProof> GetWelcomeProfileProof(
      uintptr_t profile_key) const;

  bool ConfirmRevocation(uintptr_t profile_key);
  bool ReplaceServer(uintptr_t profile_key);

  // Native packaged session acquisition is independent of supervisor
  // recovery. Expose only these safe UI states.
  enum class AcquisitionState {
    kIdle,
    kConnecting,
    kSignIn,
    kSignInAgain,
    kRetry
  };
  AcquisitionState acquisition_state(uintptr_t profile_key) const;
  void SetAcquisitionState(uintptr_t profile_key, AcquisitionState state);
  // An idle native-custody grant whose clock has passed becomes Sign in
  // again. The stored grant stays. This does not close a window or a tab.
  bool NoteGrantClock(uintptr_t profile_key, base::Time now);
  // Expiry of that idle grant, so the toolbar can wake when it passes.
  std::optional<base::Time> GrantExpiry(uintptr_t profile_key) const;
  void SetConnectionRetry(uintptr_t profile_key,
                          uint64_t attempt_id,
                          int number,
                          int limit);
  void FenceNativeCredentials(uintptr_t profile_key);
  bool MatchesProfile(uintptr_t profile_key, std::string_view stable_id) const;
  void RequireNativeCustody(uintptr_t profile_key);
  bool RequiresNativeCustody(uintptr_t profile_key) const;
  void BindNativeRoute(uintptr_t profile_key, uint64_t route_revision);
  void NotifyNativeAcquisitionSettled(uintptr_t profile_key);
  bool TryStartNativeAcquisition(uintptr_t profile_key);
  bool NativeAcquisitionCurrent(uintptr_t profile_key,
                                uint64_t attempt_id,
                                uint64_t publish_generation,
                                std::string_view recovery_generation) const;
  std::string RecoveryGeneration(uintptr_t profile_key) const;
  std::string NativeRetireBody(uintptr_t profile_key) const;

  std::string ReadStartupQueue(const StartupDocument& document, bool allow_dev);
  // Metadata only, for the same verified profile floor that can enqueue Dev.
  std::string ReadStartupFloorDevQueue(uintptr_t profile_key,
                                       const Scope& scope) const;
  std::string ReadWorkspaceStartupFloorDevQueue(
      const base::UnguessableToken& workspace_key,
      const Scope& scope) const;
  void ForgetWorkspaceQueue(const base::UnguessableToken& workspace_key);
  bool EnqueueStartupRequest(const StartupDocument& document,
                             bool allow_dev,
                             std::string_view kind,
                             std::string_view text,
                             std::string_view authority,
                             std::optional<Scope> scope,
                             std::string_view dev_project_id = {});
  bool EnqueueWorkspaceStartupRequest(const StartupDocument& document,
                                      std::string_view kind,
                                      std::string_view text,
                                      std::optional<Scope> scope,
                                      std::string_view dev_project_id = {});
  // Only the registered, interactive Composer floor can authorize this call.
  bool EnqueueStartupFloorDev(const StartupDocument& document,
                              const Scope& scope,
                              std::string_view project_id,
                              std::string_view text);
  bool EnqueueWorkspaceStartupFloorDev(const StartupDocument& document,
                                       const Scope& scope,
                                       std::string_view project_id,
                                       std::string_view text);
  std::optional<std::string> InspectStartupRequest(
      const StartupDocument& document,
      bool allow_dev,
      std::string_view id,
      std::string_view authority);
  bool CancelStartupRequest(const StartupDocument& document,
                            bool allow_dev,
                            std::string_view id,
                            std::string_view authority);
  bool BindStartupRequest(const StartupDocument& document,
                          bool allow_dev,
                          std::string_view id,
                          std::string_view authority,
                          const Scope& scope);
  bool RefreshStartupSource(const StartupDocument& document,
                            bool allow_dev,
                            std::string_view id,
                            std::string_view authority,
                            const Scope& scope);
  void FinishStartupRequest(uintptr_t profile_key,
                            std::string_view lease,
                            std::string_view stage,
                            std::string_view receipt_id);
  QueueClaimDecision BeginQueueClaim(const StartupDocument& document,
                                     bool allow_dev,
                                     std::string_view id,
                                     std::string_view stage,
                                     std::string_view authority,
                                     std::string_view principal,
                                     std::string_view workspace,
                                     int64_t navigation_at_send);
  std::string FinishQueueClaim(uintptr_t profile_key,
                               std::string_view id,
                               int64_t minted_navigation,
                               int64_t current_navigation,
                               std::optional<int> status);
  // The claim never left the browser. The row returns to queued and
  // retiredNavigationId stays unset.
  void DiscardUnsentQueueClaim(uintptr_t profile_key, std::string_view id);
  // Moves a sending row to checking. Does not record retiredNavigationId.
  // A Dev draft whose source ended before its first claim needs a fresh
  // source. The request and project identities survive this transition.
  void RetireQueuedDevSource(uintptr_t profile_key, int64_t navigation_id);
  void DemoteSendingQueueClaims(uintptr_t profile_key, int64_t navigation_id);
  void RetireWorkspaceQueuedSource(const base::UnguessableToken& workspace_key,
                                   int64_t navigation_id);
  void DemoteWorkspaceSendingQueueClaims(
      const base::UnguessableToken& workspace_key,
      int64_t navigation_id);
  QueueClaimDecision BeginWorkspaceQueueClaim(const StartupDocument& document,
                                              std::string_view id,
                                              std::string_view stage,
                                              std::string_view authority,
                                              std::string_view principal,
                                              std::string_view workspace,
                                              int64_t navigation_at_send);
  QueueClaimDecision BeginNextWorkspaceQueueClaim(
      const StartupDocument& document);
  std::string FinishWorkspaceQueueClaim(
      const base::UnguessableToken& workspace_key,
      std::string_view lease,
      const WorkspaceQueueResult& result);
  void FinishWorkspaceStartupRequest(
      const base::UnguessableToken& workspace_key,
      std::string_view lease,
      std::string_view stage,
      std::string_view receipt_id,
      bool native_execution = false);
  bool RefreshWorkspaceStartupSource(const StartupDocument& document,
                                     std::string_view id,
                                     const Scope& scope);
  // An engaged null transport means the row never sent a Workspace note.
  std::optional<WorkspaceQueueTransport> BeginWorkspaceQueueCancel(
      const StartupDocument& document,
      std::string_view id);
  void FinishWorkspaceQueueCancel(const base::UnguessableToken& workspace_key,
                                  std::string_view id);

  // Empty when the document may not see the session. Otherwise a
  // NativeContext object. `authority` is the display handle. `saved` is
  // null unless the browser-side grant check would pass at `now`.
  std::string ContextJson(const StartupDocument& document,
                          bool allow_dev,
                          base::Time now);

  uint64_t AddListener(Listener listener);
  void RemoveListener(uint64_t id);

  std::string process_nonce() const;
  std::string profile_nonce_for_testing(uintptr_t profile_key) const;
  uint64_t epoch_for_testing(uintptr_t profile_key) const;
  uint64_t publish_generation_for_testing(uintptr_t profile_key) const;
  std::string authority_for_testing(uintptr_t profile_key);
  std::string display_handle_for_testing(uintptr_t profile_key);
  std::string installation_id_for_testing() const;
  std::string engine_session_generation_for_testing(
      uintptr_t profile_key) const;
  std::string engine_key_id_for_testing(uintptr_t profile_key) const;
  std::string mac_for_testing(uintptr_t profile_key) const;
  bool local_error_for_testing(uintptr_t profile_key) const;
  std::string generation_for_testing(uintptr_t profile_key) const;
  RecoveryState recovery_for_testing(uintptr_t profile_key) const;
  bool probe_armed_for_testing(uintptr_t profile_key) const;
  bool pending_retire_for_testing(uintptr_t profile_key) const;
  bool retire_in_flight_for_testing(uintptr_t profile_key) const;
  uint64_t attempt_id_for_testing(uintptr_t profile_key) const;
  int exchange_attempts_for_testing(uintptr_t profile_key) const;
  std::optional<int64_t> retired_navigation_for_testing(
      uintptr_t profile_key) const;

 private:
  struct Grant {
    Projection projection;
    std::string revision;
    std::string digest;
    Scope scope;
    base::Time expiry;
    uint64_t epoch = 0;
    std::string process_nonce;
    std::string profile_nonce;
    std::string installation_id;
    std::string key_id;
    std::string engine_session_generation;
    std::string engine_key_id;
    std::string mac;
    std::string boot_id;
    std::optional<std::array<uint8_t, 32>> bearer_tag;
  };

  struct Profile {
    std::string stable_id;
    std::string profile_nonce;
    uint64_t epoch = 0;
    uint64_t publish_generation = 0;
    std::optional<Scope> scope;
    std::optional<Grant> grant;
    RecoveryState recovery = RecoveryState::kUnknown;
    std::string generation = "0";
    uint64_t generation_clock = 0;
    DisplayMode mode = DisplayMode::kWork;
    std::optional<std::array<uint8_t, 32>> bearer_tag;
    std::string ciphertext;
    KeyStatus key;
    bool saw_key = false;
    bool local_error = false;
    AcquisitionState acquisition = AcquisitionState::kIdle;
    int connection_retry_number = 0;
    int connection_retry_limit = 0;
    bool requires_native_custody = false;
    std::optional<uint64_t> native_route_revision;
    bool exchange_in_flight = false;
    int exchange_attempts = 0;
    uint64_t attempt_id = 0;
    bool probe_armed = false;
    bool pending_retire = false;
    // A restored window cannot silently undo a local retirement in this
    // browser process after the pending retirement POST settles.
    bool workspace_parent_exchange_fenced = false;
    bool retire_in_flight = false;
    uint64_t retire_post_id = 0;
    std::string retire_process_nonce;
    std::string retire_profile_nonce;
    uint64_t retire_epoch = 0;
    std::optional<int64_t> retired_navigation_id;
    std::optional<int64_t> last_revalidate_navigation;
    std::vector<StartupQueueRow> queue;
    uint64_t next_queue_sequence = 0;
    // In memory only. Rotates when the epoch changes. Never the process nonce.
    std::string display_handle;
  };

  struct WorkspaceQueue {
    Scope scope;
    std::string authority;
    uint64_t next_sequence = 0;
    std::vector<StartupQueueRow> rows;
    scoped_refptr<WorkspaceQueueChildPin> latest_child =
        base::MakeRefCounted<WorkspaceQueueChildPin>();
  };

  Profile* Find(uintptr_t profile_key);
  const Profile* Find(uintptr_t profile_key) const;
  Profile* Ensure(uintptr_t profile_key);
  void Load(Profile* profile);
  bool Persist(Profile* profile);
  bool Retire(uintptr_t profile_key,
              Profile* profile,
              std::optional<Scope> scope,
              bool schedule_authority_post);
  void MaybeDeliverRetire(uintptr_t profile_key);
  // The attempt that still owns kConnecting is about to move. Settle that
  // state before attempt_id changes. This does not notify: SetAcquisitionState
  // would publish while the old attempt still looks current.
  void ReleaseOwnedConnecting(Profile* profile);
  void SyncKey(uintptr_t profile_key, Profile* profile);
  StartupQueueRow* FindQueueRow(Profile* profile, std::string_view id);
  std::string OpaqueToken(std::string_view prefix) const;
  bool QueueDocumentOk(const StartupDocument& document, bool allow_dev) const;
  void Notify(uintptr_t profile_key, bool auth_lost);
  void RotateDisplayHandle(Profile* profile);
  // Browser-process grant binding. Contains the process nonce.
  std::string Authority(const Profile& profile) const;
  bool GrantAllows(const Profile& profile,
                   std::string_view authority,
                   std::string_view revision,
                   base::Time now) const;
  StartupRecord ToRecord(const Profile& profile) const;

  raw_ptr<StartupStore> store_;
  raw_ptr<StartupCipher> cipher_;
  std::string installation_id_;
  std::string process_nonce_hex_;
  bool offline_grants_enabled_ = true;
  bool deliver_retires_ = false;
  bool launch_claimed_ = false;
  std::map<uintptr_t, Profile> profiles_;
  std::map<base::UnguessableToken, WorkspaceQueue> workspace_queues_;
  std::map<uint64_t, Listener> listeners_;
  uint64_t next_listener_ = 1;
  SEQUENCE_CHECKER(sequence_checker_);
};

StartupSession& GetStartupSession();
SealingCipher& GetProcessSealingCipher();

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_SESSION_H_
