// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_passphrase.h"

#include <cstdint>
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
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/sync/base/data_type.h"
#include "components/sync/base/passphrase_enums.h"
#include "components/sync/base/pref_names.h"
#include "components/sync/base/user_selectable_type.h"
#include "components/sync/service/sync_service.h"
#include "components/sync/service/sync_service_observer.h"
#include "components/sync/service/sync_user_settings.h"

namespace magican::sync {

namespace {

const char kGlueKey[] = "magican.sync.passphrase_glue";

// The types the user left on. History also needs explicit opt-in and both
// encrypted types in the active Nigori policy; Passwords needs the explicit
// Magican Passwords opt-in (dark PR35 pref, design profile.html §5).
syncer::UserSelectableTypeSet EnabledUserTypes(
    const PrefService& prefs,
    const syncer::SyncUserSettings& settings) {
  return SelectedMagicanSyncTypes(
      prefs,
      settings.GetAllEncryptedDataTypes().HasAll(
          syncer::kMagicanEncryptedHistoryTypes));
}

// The staged selection is an explicit allowlist: SelectTypes writes exactly
// what EnabledUserTypes returns (the glue toggles plus the gated History and
// Passwords opt-ins) and never composes in anything the stock selection
// carries — the stock default is Sync Everything, which expands to every
// registered group (Autofill included; sync_prefs.cc).

class PassphraseGlue : public syncer::SyncServiceObserver,
                       public base::SupportsUserData::Data {
 public:
  PassphraseGlue(Profile* profile,
                 std::string sync_profile_id,
                 syncer::SyncService* service)
      : profile_(profile),
        sync_profile_id_(std::move(sync_profile_id)),
        service_(service) {
    observation_.Observe(service_);
    pref_registrar_.Init(profile_->GetPrefs());
    pref_registrar_.Add(kSyncBookmarksPref,
                        base::BindRepeating(&PassphraseGlue::Apply,
                                            base::Unretained(this)));
    pref_registrar_.Add(kSyncTabsPref,
                        base::BindRepeating(&PassphraseGlue::Apply,
                                            base::Unretained(this)));
    pref_registrar_.Add(kSyncPreferencesPref,
                        base::BindRepeating(&PassphraseGlue::Apply,
                                            base::Unretained(this)));
    pref_registrar_.Add(
        kPairedBookmarkJoinPref,
        base::BindRepeating(&PassphraseGlue::Apply, base::Unretained(this)));
    pref_registrar_.Add(
        syncer::prefs::kMagicanSyncHistory,
        base::BindRepeating(&PassphraseGlue::Apply, base::Unretained(this)));
    pref_registrar_.Add(
        syncer::prefs::kMagicanSyncExtensions,
        base::BindRepeating(&PassphraseGlue::Apply, base::Unretained(this)));
    pref_registrar_.Add(
        syncer::prefs::kMagicanSyncPasswords,
        base::BindRepeating(&PassphraseGlue::Apply, base::Unretained(this)));
    Apply();
  }
  PassphraseGlue(const PassphraseGlue&) = delete;
  PassphraseGlue& operator=(const PassphraseGlue&) = delete;
  ~PassphraseGlue() override = default;

  // The key in the Keychain changed (made or joined): load it again.
  void KeyChanged() {
    ++key_revision_;
    loading_ = false;
    key_.reset();
    key_absent_ = false;
    decryption_failed_ = false;
    encryption_requested_ = false;
    Apply();
  }

  void AllowStagedBookmarkSync(bool allow) {
    staged_bookmark_sync_ = allow;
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
    // User types only once the custom passphrase is in use and decrypts, and
    // only the ones this profile left on. A type pref changed live re-enters
    // through OnStateChanged with nothing further to select.
    const bool decrypted =
        passphrase_type == syncer::PassphraseType::kCustomPassphrase &&
        !settings->IsPassphraseRequired();
    const auto& prefs = *profile_->GetPrefs();
    if (prefs.GetBoolean(kFreshSetApplyPendingPref) &&
        FreshSetApplyConfirmed(passphrase_type,
                               settings->IsPassphraseRequired(),
                               service_->IsEngineInitialized())) {
      // The owed fresh-set apply (kFreshSetApplyPendingPref) has landed: the
      // initialized transport for the staged identity reports the custom
      // passphrase in use and not required, so the key on this Mac decrypts
      // the hub's Nigori and the selected types are applying. Drop the
      // notice pref here so the scoped Settings surface stops offering
      // recovery, and a later relaunch does not re-show it.
      profile_->GetPrefs()->ClearPref(kFreshSetApplyPendingPref);
    }
    syncer::UserSelectableTypeSet types;
    if (decrypted) {
      const auto& pending = prefs.GetDict(kPairedBookmarkJoinPref);
      if (pending.empty()) {
        types = EnabledUserTypes(prefs, *settings);
      } else if (staged_bookmark_sync_) {
        types.Put(syncer::UserSelectableType::kBookmarks);
      }
    }
    SelectTypes(types);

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
    // `types` is already the Magican allowlist (SelectedMagicanSyncTypes), so
    // the staged join admits exactly those types — never anything the stock
    // selection happens to carry. A fresh or reused stock selection defaults
    // to Sync Everything (kSyncKeepEverythingSynced on), which expands
    // GetSelectedTypes() to every registered selectable group, Autofill
    // included; composing that in would silently opt those records into the
    // joined Magican set, so the explicit write below bounds the admitted set
    // to the allowlist instead. This holds through the staged-join window
    // (only Bookmarks is armed there) and leaves stock (non-Magican)
    // profiles untouched — only this glue runs on a Magican profile.
    // Credential custody does not depend on this either: the engine admits
    // PASSWORDS only when the Magican opt-in is on and never admits passkeys
    // (sync_user_settings_impl.cc).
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
    ReadSyncKey(sync_profile_id_,
                base::BindOnce(&PassphraseGlue::OnKeyLoaded,
                               weak_factory_.GetWeakPtr(), key_revision_));
  }

  void OnKeyLoaded(uint64_t revision, std::optional<StoredSyncKey> key) {
    if (revision != key_revision_) {
      return;
    }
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

  const raw_ptr<Profile> profile_;
  const std::string sync_profile_id_;
  raw_ptr<syncer::SyncService> service_;
  std::optional<StoredSyncKey> key_;
  uint64_t key_revision_ = 0;
  bool loading_ = false;
  bool key_absent_ = false;
  bool staged_bookmark_sync_ = false;
  bool decryption_failed_ = false;
  bool encryption_requested_ = false;
  base::ScopedObservation<syncer::SyncService, syncer::SyncServiceObserver>
      observation_{this};
  PrefChangeRegistrar pref_registrar_;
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

bool FreshSetApplyConfirmed(
    std::optional<syncer::PassphraseType> passphrase_type,
    bool passphrase_required,
    bool engine_initialized) {
  // Only the initialized transport for the staged identity confirms the
  // apply. During initialization GetPassphraseType() reads the cached
  // preference and IsPassphraseRequired() is false (kUnknownDuring-
  // Initialization), so a cached custom type must not count yet.
  return engine_initialized &&
         passphrase_type == syncer::PassphraseType::kCustomPassphrase &&
         !passphrase_required;
}

void AttachPassphraseGlue(Profile& profile, syncer::SyncService* service) {
  std::optional<SyncSettings> settings = ReadSyncSettings(*profile.GetPrefs());
  if (!settings || !service) {
    return;
  }
  profile.SetUserData(
      kGlueKey, std::make_unique<PassphraseGlue>(
                    &profile, std::move(settings->sync_profile_id), service));
}

void ReloadSyncKey(Profile& profile) {
  NotifyKeyChanged(profile.GetWeakPtr());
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

void VerifyInstalledPairedSyncKey(Profile& profile,
                                  std::string_view sync_profile_id,
                                  const SyncKey& key,
                                  base::OnceCallback<void(bool)> reply) {
  ReadSyncKey(std::string(sync_profile_id), base::BindOnce(
      [](base::WeakPtr<Profile> profile, std::string id, SyncKey key,
         base::OnceCallback<void(bool)> reply, std::optional<StoredSyncKey> existing) {
        const auto settings = profile ? ReadSyncSettings(*profile->GetPrefs()) : std::nullopt;
        const auto* completed = profile ? &profile->GetPrefs()->GetDict(kCompletedPairedBookmarkJoinPref) : nullptr;
        const auto* pending = completed ? completed->FindDict("pending") : nullptr;
        const auto* saved_id = pending ? pending->FindString("sync_profile") : nullptr;
        const auto* attempt = completed ? completed->FindString("attempt") : nullptr;
        std::move(reply).Run(profile && settings && settings->sync_profile_id == id &&
            profile->GetPrefs()->GetDict(kPairedBookmarkJoinPref).empty() &&
            saved_id && *saved_id == id && attempt && !attempt->empty() &&
            existing && existing->key == key);
      }, profile.GetWeakPtr(), std::string(sync_profile_id), key, std::move(reply)));
}

void InstallVerifiedPairedSyncKey(Profile& profile,
                                  std::string_view sync_profile_id,
                                  const SyncKey& key,
                                  base::OnceCallback<void(bool)> reply) {
  ReadSyncKey(
      std::string(sync_profile_id),
      base::BindOnce(
          [](base::WeakPtr<Profile> profile, std::string id, SyncKey key,
             base::OnceCallback<void(bool)> reply,
             std::optional<StoredSyncKey> existing) {
            auto settings =
                profile ? ReadSyncSettings(*profile->GetPrefs()) : std::nullopt;
            if (!settings || settings->sync_profile_id != id ||
                profile->GetPrefs()->GetDict(kPairedBookmarkJoinPref).empty()) {
              std::move(reply).Run(false);
              return;
            }
            if (existing) {
              const bool same = existing->key == key;
              if (same) {
                NotifyKeyChanged(profile);
              }
              std::move(reply).Run(same);
              return;
            }
            WriteSyncKey(
                id, StoredSyncKey{key, SyncKeyRole::kJoined},
                /*replace=*/false,
                base::BindOnce(
                    [](base::WeakPtr<Profile> profile,
                       base::OnceCallback<void(bool)> reply, bool stored) {
                      if (stored) {
                        NotifyKeyChanged(profile);
                      }
                      std::move(reply).Run(stored);
                    },
                    profile, std::move(reply)));
          },
          profile.GetWeakPtr(), std::string(sync_profile_id), key,
          std::move(reply)));
}

void AllowStagedBookmarkSync(Profile& profile, bool allow) {
  if (PassphraseGlue* glue = GlueFor(profile)) {
    glue->AllowStagedBookmarkSync(allow);
  }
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
                    // A Mac that joined with a code decrypts with it. Showing the
                    // code again would hand the passphrase back to the page.
                    std::move(reply).Run(
                        stored && stored->role == SyncKeyRole::kCreated
                            ? std::optional<std::string>(
                                  SyncKeyToCode(stored->key))
                            : std::nullopt);
                  },
                  std::move(reply)));
}

}  // namespace magican::sync
