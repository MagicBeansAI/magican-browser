// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_passphrase.h"

#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/supports_user_data.h"
#include "chrome/browser/magican/sync/magican_sync_key.h"
#include "chrome/browser/magican/sync/magican_sync_key_store.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"
#include "chrome/browser/profiles/profile.h"
#include "components/prefs/pref_service.h"
#include "components/sync/base/passphrase_enums.h"
#include "components/sync/base/user_selectable_type.h"
#include "components/sync/service/sync_service.h"
#include "components/sync/service/sync_service_observer.h"
#include "components/sync/service/sync_user_settings.h"

namespace magican::sync {

namespace {

const char kGlueKey[] = "magican.sync.passphrase_glue";

// The v1 types (design §6, C1 approval): bookmarks, open tabs, settings.
// Passwords (F6), history (F7) and extensions come in their own slices.
syncer::UserSelectableTypeSet V1Types() {
  return {syncer::UserSelectableType::kBookmarks,
          syncer::UserSelectableType::kTabs,
          syncer::UserSelectableType::kPreferences};
}

class PassphraseGlue : public syncer::SyncServiceObserver,
                       public base::SupportsUserData::Data {
 public:
  PassphraseGlue(std::string sync_profile_id, syncer::SyncService* service)
      : sync_profile_id_(std::move(sync_profile_id)), service_(service) {
    observation_.Observe(service_);
    Apply();
  }
  PassphraseGlue(const PassphraseGlue&) = delete;
  PassphraseGlue& operator=(const PassphraseGlue&) = delete;
  ~PassphraseGlue() override = default;

  // The key in the Keychain changed (made or joined): load it again.
  void KeyChanged() {
    key_.reset();
    key_absent_ = false;
    decryption_failed_ = false;
    encryption_requested_ = false;
    Apply();
  }

  // syncer::SyncServiceObserver:
  void OnStateChanged(syncer::SyncService* sync) override { Apply(); }
  void OnSyncShutdown(syncer::SyncService* sync) override {
    observation_.Reset();
    service_ = nullptr;
  }

 private:
  void Apply() {
    if (!service_) {
      return;
    }
    syncer::SyncUserSettings* settings = service_->GetUserSettings();
    const auto passphrase_type = settings->GetPassphraseType();
    // User types only once the custom passphrase is in use and decrypts.
    SelectTypes(passphrase_type == syncer::PassphraseType::kCustomPassphrase &&
                        !settings->IsPassphraseRequired()
                    ? V1Types()
                    : syncer::UserSelectableTypeSet());

    if (!key_) {
      LoadKey();
      return;
    }
    if (!service_->IsEngineInitialized()) {
      return;
    }
    const std::string passphrase = SyncKeyToPassphrase(key_->key);
    if (settings->IsPassphraseRequired()) {
      // Supplied again whenever asked. A key that does not decrypt (another
      // sync profile's code, say) is tried once per key.
      if (!decryption_failed_ &&
          !settings->SetDecryptionPassphrase(passphrase)) {
        decryption_failed_ = true;
      }
      return;
    }
    // Only the Mac that made the key sets it, and only once the hub's Nigori
    // is known and is not custom yet. The hub keeps the first custom Nigori;
    // any other Mac then decrypts with the same key.
    if (key_->role == SyncKeyRole::kCreated && !encryption_requested_ &&
        passphrase_type && !syncer::IsExplicitPassphrase(*passphrase_type) &&
        settings->IsCustomPassphraseAllowed()) {
      encryption_requested_ = true;
      settings->SetEncryptionPassphrase(passphrase);
    }
  }

  void SelectTypes(syncer::UserSelectableTypeSet types) {
    syncer::SyncUserSettings* settings = service_->GetUserSettings();
    if (!settings->IsSyncEverythingEnabled() &&
        settings->GetSelectedTypes() == types) {
      return;
    }
    // Re-enters Apply() through OnStateChanged with nothing left to change.
    settings->SetSelectedTypes(/*sync_everything=*/false, types);
  }

  void LoadKey() {
    // One read at a time, and none after a read found no key: the next one
    // comes with KeyChanged().
    if (loading_ || key_absent_) {
      return;
    }
    loading_ = true;
    ReadSyncKey(sync_profile_id_, base::BindOnce(&PassphraseGlue::OnKeyLoaded,
                                                 weak_factory_.GetWeakPtr()));
  }

  void OnKeyLoaded(std::optional<StoredSyncKey> key) {
    loading_ = false;
    if (!key) {
      key_absent_ = true;
      // No key on this Mac yet: the sync page makes or joins one, then
      // KeyChanged() loads it.
      return;
    }
    key_ = std::move(key);
    Apply();
  }

  const std::string sync_profile_id_;
  raw_ptr<syncer::SyncService> service_;
  std::optional<StoredSyncKey> key_;
  bool loading_ = false;
  bool key_absent_ = false;
  bool decryption_failed_ = false;
  bool encryption_requested_ = false;
  base::ScopedObservation<syncer::SyncService, syncer::SyncServiceObserver>
      observation_{this};
  base::WeakPtrFactory<PassphraseGlue> weak_factory_{this};
};

PassphraseGlue* GlueFor(Profile& profile) {
  return static_cast<PassphraseGlue*>(profile.GetUserData(kGlueKey));
}

void NotifyKeyChanged(base::WeakPtr<Profile> profile) {
  if (!profile) {
    return;
  }
  if (PassphraseGlue* glue = GlueFor(*profile)) {
    glue->KeyChanged();
  }
}

}  // namespace

void AttachPassphraseGlue(Profile& profile, syncer::SyncService* service) {
  std::optional<SyncSettings> settings = ReadSyncSettings(*profile.GetPrefs());
  if (!settings || !service) {
    return;
  }
  profile.SetUserData(kGlueKey,
                      std::make_unique<PassphraseGlue>(
                          std::move(settings->sync_profile_id), service));
}

void CreateSyncKey(Profile& profile,
                   base::OnceCallback<void(std::optional<std::string>)> reply) {
  std::optional<SyncSettings> settings = ReadSyncSettings(*profile.GetPrefs());
  if (!settings) {
    std::move(reply).Run(std::nullopt);
    return;
  }
  const StoredSyncKey stored{GenerateSyncKey(), SyncKeyRole::kCreated};
  WriteSyncKey(
      settings->sync_profile_id, stored, /*replace=*/false,
      base::BindOnce(
          [](base::WeakPtr<Profile> profile, std::string code,
             base::OnceCallback<void(std::optional<std::string>)> reply,
             bool stored) {
            if (!stored) {
              std::move(reply).Run(std::nullopt);
              return;
            }
            NotifyKeyChanged(profile);
            std::move(reply).Run(std::move(code));
          },
          profile.GetWeakPtr(), SyncKeyToCode(stored.key), std::move(reply)));
}

void JoinWithSyncCode(Profile& profile,
                      std::string_view code,
                      base::OnceCallback<void(bool)> reply) {
  std::optional<SyncSettings> settings = ReadSyncSettings(*profile.GetPrefs());
  std::optional<SyncKey> key = SyncKeyFromCode(code);
  if (!settings || !key) {
    std::move(reply).Run(false);
    return;
  }
  WriteSyncKey(settings->sync_profile_id,
               StoredSyncKey{*key, SyncKeyRole::kJoined}, /*replace=*/false,
               base::BindOnce(
                   [](base::WeakPtr<Profile> profile,
                      base::OnceCallback<void(bool)> reply, bool stored) {
                     if (stored) {
                       NotifyKeyChanged(profile);
                     }
                     std::move(reply).Run(stored);
                   },
                   profile.GetWeakPtr(), std::move(reply)));
}

void GetSyncCode(Profile& profile,
                 base::OnceCallback<void(std::optional<std::string>)> reply) {
  std::optional<SyncSettings> settings = ReadSyncSettings(*profile.GetPrefs());
  if (!settings) {
    std::move(reply).Run(std::nullopt);
    return;
  }
  ReadSyncKey(settings->sync_profile_id,
              base::BindOnce(
                  [](base::OnceCallback<void(std::optional<std::string>)> reply,
                     std::optional<StoredSyncKey> stored) {
                    std::move(reply).Run(
                        stored ? std::optional<std::string>(
                                     SyncKeyToCode(stored->key))
                               : std::nullopt);
                  },
                  std::move(reply)));
}

}  // namespace magican::sync
