// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_prefs.h"

#include "base/strings/string_util.h"
#include "components/pref_registry/pref_registry_syncable.h"
#include "components/prefs/pref_service.h"
#include "components/sync/base/data_type.h"
#include "components/sync/base/pref_names.h"
#include "components/sync/base/user_selectable_type.h"

namespace magican::sync {

namespace {
constexpr std::string_view kSyncProfileIdPrefix = "sp_";
constexpr size_t kSyncProfileIdHexLength = 32;
}  // namespace

void RegisterProfilePrefs(user_prefs::PrefRegistrySyncable* registry) {
  // Neither is syncable: Magican's own settings (server, route, pins) must
  // never travel through sync (design §6).
  registry->RegisterStringPref(kSyncProfileIdPref, std::string());
  registry->RegisterStringPref(kSyncRoutePref, std::string());
  registry->RegisterDictionaryPref(kSyncPipeScopePref);
  // Default on. The passphrase glue still selects nothing until the custom
  // passphrase is in use, and selects a type outside these three only on an
  // explicit opt-in (History, Passwords).
  registry->RegisterBooleanPref(kSyncBookmarksPref, true);
  registry->RegisterBooleanPref(kSyncTabsPref, true);
  registry->RegisterBooleanPref(kSyncPreferencesPref, true);
  registry->RegisterDictionaryPref(kPairedBookmarkJoinPref);
  registry->RegisterDictionaryPref(kCompletedPairedBookmarkJoinPref);
  registry->RegisterBooleanPref(kResumePairedBookmarkJoinPref, false);
  registry->RegisterBooleanPref(kResumePairedJoinPlanPref, false);
  registry->RegisterBooleanPref(kFreshSetApplyPendingPref, false);
}

syncer::UserSelectableTypeSet SelectedMagicanSyncTypes(
    const PrefService& prefs,
    bool history_encrypted) {
  syncer::UserSelectableTypeSet types;
  if (prefs.GetBoolean(kSyncBookmarksPref)) {
    types.Put(syncer::UserSelectableType::kBookmarks);
  }
  if (prefs.GetBoolean(kSyncTabsPref)) {
    types.Put(syncer::UserSelectableType::kTabs);
  }
  if (prefs.GetBoolean(kSyncPreferencesPref)) {
    types.Put(syncer::UserSelectableType::kPreferences);
  }
  if (prefs.GetBoolean(syncer::prefs::kMagicanSyncHistory) &&
      history_encrypted) {
    types.Put(syncer::UserSelectableType::kHistory);
  }
  // Website logins come over only when the Magican Passwords opt-in is on
  // (design profile.html §5; dark PR35 pref, default off).
  if (prefs.GetBoolean(syncer::prefs::kMagicanSyncPasswords)) {
    types.Put(syncer::UserSelectableType::kPasswords);
  }
  if (prefs.GetBoolean(syncer::prefs::kMagicanSyncExtensions)) {
    types.Put(syncer::UserSelectableType::kExtensions);
  }
  return types;
}

bool IsValidSyncProfileId(std::string_view id) {
  if (!id.starts_with(kSyncProfileIdPrefix)) {
    return false;
  }
  const std::string_view hex = id.substr(kSyncProfileIdPrefix.size());
  if (hex.size() != kSyncProfileIdHexLength) {
    return false;
  }
  for (const char c : hex) {
    if (!base::IsAsciiDigit(c) && !(c >= 'a' && c <= 'f')) {
      return false;
    }
  }
  return true;
}

std::optional<SyncSettings> ReadSyncSettings(const PrefService& prefs) {
  const std::string& id = prefs.GetString(kSyncProfileIdPref);
  if (!IsValidSyncProfileId(id)) {
    return std::nullopt;
  }
  const std::string& route = prefs.GetString(kSyncRoutePref);
  SyncSettings settings;
  settings.sync_profile_id = id;
  if (route == kRouteLocal) {
    settings.route = SyncRoute::kLocal;
  } else if (route == kRoutePipe) {
    settings.route = SyncRoute::kPipe;
    const auto& scope = prefs.GetDict(kSyncPipeScopePref);
    if (!scope.empty()) {
      const auto* owner = scope.FindString("owner");
      const auto* principal = scope.FindString("principal");
      const auto* origin = scope.FindString("origin");
      const auto* workspace = scope.FindString("workspace");
      const auto* device = scope.FindString("device");
      const auto* server = scope.FindString("server");
      const auto* peer = scope.FindString("peer");
      const auto* scope_id = scope.FindString("sync_profile");
      if (!owner || owner->empty() || !principal || principal->empty() ||
          !origin || origin->empty() || !workspace || workspace->empty() ||
          !device || device->empty() || !server || server->empty() ||
          !peer || peer->empty() || !scope_id || *scope_id != id) {
        return std::nullopt;
      }
      settings.pipe_scope = SyncPipeScope{*owner, *principal, *origin, *workspace, *device,
                                          *server, *peer};
    }
  } else {
    return std::nullopt;
  }
  return settings;
}

}  // namespace magican::sync
