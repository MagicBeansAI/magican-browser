// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/sync_settings_state.h"

#include <utility>

#include "base/files/file_path.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/values.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/browser_thread.h"

namespace magican::settings_ui {

namespace {

std::set<base::FilePath>& PendingRelaunchProfiles() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  static base::NoDestructor<std::set<base::FilePath>> paths;
  return *paths;
}

}  // namespace

void RecordNewProfileRelaunch(const base::FilePath& profile_path) {
  PendingRelaunchProfiles().insert(profile_path);
}

bool HasNewProfileRelaunch(const base::FilePath& profile_path) {
  return PendingRelaunchProfiles().contains(profile_path);
}

void DismissNewProfileRelaunch(const base::FilePath& profile_path) {
  PendingRelaunchProfiles().erase(profile_path);
}

bool CanCreateSyncBrowserProfile(const PrefService* local_state) {
  // Read on each checkpoint. Enterprise policy can change across an async
  // scan or a hub request. A profile created here has no Google sign-in.
  return local_state &&
         local_state->GetBoolean(prefs::kBrowserAddPersonEnabled) &&
         !local_state->GetBoolean(prefs::kForceBrowserSignin);
}

std::optional<std::string> ResolveSignInSetProfileDirectory(
    const base::DictValue& mappings,
    std::string_view principal,
    std::string_view sign_in_set) {
  if (principal.empty() || sign_in_set.empty() ||
      principal.find('/') != std::string_view::npos ||
      sign_in_set.find('/') != std::string_view::npos) {
    return std::nullopt;
  }
  const auto* directory =
      mappings.FindString(base::StrCat({principal, "/", sign_in_set}));
  if (!directory || directory->empty()) {
    return std::nullopt;
  }
  const base::FilePath relative = base::FilePath::FromUTF8Unsafe(*directory);
  if (relative != relative.BaseName() || relative.ReferencesParent() ||
      *directory == "." || *directory == "..") {
    return std::nullopt;
  }
  return *directory;
}

bool HasWorkspaceSyncTabsBinding(const base::DictValue& status,
                                 const base::DictValue& profile,
                                 std::string_view sign_in_set,
                                 std::string_view generation) {
  const auto matches = [&](const base::DictValue* binding) {
    if (!binding) {
      return false;
    }
    const auto* set = binding->FindString("sign_in_set");
    const auto* revision = binding->FindString("workspace_generation");
    return set && *set == sign_in_set && revision && *revision == generation;
  };
  return !sign_in_set.empty() && !generation.empty() &&
         matches(status.FindDict("binding_target")) &&
         matches(profile.FindDict("sign_in_binding"));
}

bool HasPairedWorkspaceTabsBinding(const base::DictValue& offer,
                                   std::string_view principal,
                                   std::string_view workspace,
                                   std::string_view sign_in_set,
                                   std::string_view generation,
                                   std::string_view profile_id) {
  const auto* binding = offer.FindDict("binding");
  const auto* profile = offer.FindDict("profile");
  const auto matches = [](const base::DictValue& dict, std::string_view key,
                          std::string_view expected) {
    const auto* value = dict.FindString(key);
    return !expected.empty() && value && *value == expected;
  };
  return binding && profile && matches(offer, "principal", principal) &&
         matches(offer, "workspace_id", workspace) &&
         matches(*binding, "sign_in_set", sign_in_set) &&
         matches(*binding, "workspace_generation", generation) &&
         matches(*profile, "id", profile_id) &&
         profile->FindBool("confirmed").value_or(false) &&
         profile->FindBool("joined").value_or(false);
}

// static
scoped_refptr<SyncIdHold> SyncIdHold::TryAcquire(const std::string& id) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (!Reserved().insert(id).second) {
    return nullptr;
  }
  return base::WrapRefCounted(new SyncIdHold(id));
}

SyncIdHold::SyncIdHold(std::string id) : id_(std::move(id)) {}

SyncIdHold::~SyncIdHold() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  Reserved().erase(id_);
}

// static
std::set<std::string>& SyncIdHold::Reserved() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  static base::NoDestructor<std::set<std::string>> ids;
  return *ids;
}

}  // namespace magican::settings_ui
