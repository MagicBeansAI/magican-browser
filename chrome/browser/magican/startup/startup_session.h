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

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/sequence_checker.h"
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
  // Production stays off, matching the engine's OFFLINE_GRANTS default.
  // A test opens the gate. Document claims stay unwired either way.
  void SetOfflineGrantsForTesting(bool enabled);
  bool TryStartExchange(uintptr_t profile_key);
  void FinishExchange(uintptr_t profile_key);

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
  bool ConfirmRevocation(uintptr_t profile_key);
  bool ReplaceServer(uintptr_t profile_key);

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
  std::string engine_session_generation_for_testing(uintptr_t profile_key) const;
  std::string engine_key_id_for_testing(uintptr_t profile_key) const;
  std::string mac_for_testing(uintptr_t profile_key) const;
  bool local_error_for_testing(uintptr_t profile_key) const;
  std::string generation_for_testing(uintptr_t profile_key) const;
  RecoveryState recovery_for_testing(uintptr_t profile_key) const;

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
    bool exchange_in_flight = false;
    int exchange_attempts = 0;
    // In memory only. Rotates when the epoch changes. Never the process nonce.
    std::string display_handle;
  };

  Profile* Find(uintptr_t profile_key);
  const Profile* Find(uintptr_t profile_key) const;
  Profile* Ensure(uintptr_t profile_key);
  void Load(Profile* profile);
  bool Persist(Profile* profile);
  bool Retire(uintptr_t profile_key, Profile* profile, std::optional<Scope> scope);
  void SyncKey(uintptr_t profile_key, Profile* profile);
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
  bool offline_grants_enabled_ = false;
  bool launch_claimed_ = false;
  std::map<uintptr_t, Profile> profiles_;
  std::map<uint64_t, Listener> listeners_;
  uint64_t next_listener_ = 1;
  SEQUENCE_CHECKER(sequence_checker_);
};

StartupSession& GetStartupSession();
SealingCipher& GetProcessSealingCipher();

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_SESSION_H_
