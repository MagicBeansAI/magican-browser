// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_UI_SYNC_SETTINGS_STATE_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_UI_SYNC_SETTINGS_STATE_H_

#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "components/sync/base/data_type.h"

class PrefService;

namespace base {
class DictValue;
class FilePath;
}  // namespace base

namespace magican::settings_ui {

bool CanCreateSyncBrowserProfile(const PrefService* local_state);

// Maps (principal, sign_in_set) to its Chromium profile directory in
// prefs::kMagicanWorkspaceProfiles. Returns nullopt when unmapped or when the
// stored value is not a safe single path component.
std::optional<std::string> ResolveSignInSetProfileDirectory(
    const base::DictValue& mappings,
    std::string_view principal,
    std::string_view sign_in_set);

bool HasWorkspaceSyncTabsBinding(const base::DictValue& status,
                                 const base::DictValue& profile,
                                 std::string_view sign_in_set);

// Matches the paired offer by login owner (principal), sign-in set, and
// confirmed joined profile. The workspace that created the profile does not
// own the binding: every window sharing the sign-in set uses it.
bool HasPairedWorkspaceTabsBinding(const base::DictValue& offer,
                                   std::string_view principal,
                                   std::string_view sign_in_set,
                                   std::string_view profile_id);

struct WorkspaceSyncHistoryState {
  bool supported;
  bool enabled;
  bool can_enable;
};

inline WorkspaceSyncHistoryState GetWorkspaceSyncHistoryState(
    syncer::DataTypeSet encrypted_types,
    bool unlocked,
    bool opted_in) {
  const bool supported =
      encrypted_types.HasAll(syncer::kMagicanEncryptedHistoryTypes);
  const bool can_enable = supported && unlocked;
  return {supported, can_enable && opted_in, can_enable};
}

// The browser keeps the notice by originating profile for the current run,
// including while that profile has no open windows.
void RecordNewProfileRelaunch(const base::FilePath& profile_path);
bool HasNewProfileRelaunch(const base::FilePath& profile_path);
void DismissNewProfileRelaunch(const base::FilePath& profile_path);

// Allow one in-flight join per hub ID on the UI thread. The last operation
// reference releases the ID, including when its callback is cancelled.
class SyncIdHold : public base::RefCounted<SyncIdHold> {
 public:
  static scoped_refptr<SyncIdHold> TryAcquire(const std::string& id);

  SyncIdHold(const SyncIdHold&) = delete;
  SyncIdHold& operator=(const SyncIdHold&) = delete;

 private:
  friend class base::RefCounted<SyncIdHold>;

  explicit SyncIdHold(std::string id);
  ~SyncIdHold();

  static std::set<std::string>& Reserved();
  const std::string id_;
};

}  // namespace magican::settings_ui

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_UI_SYNC_SETTINGS_STATE_H_
