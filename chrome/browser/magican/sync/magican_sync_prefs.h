// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_PREFS_H_
#define CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_PREFS_H_

#include <optional>
#include <string>
#include <string_view>

#include "components/sync/base/user_selectable_type.h"

class PrefService;

namespace user_prefs {
class PrefRegistrySyncable;
}

namespace magican::sync {

// Magican profile sync, per local profile (design §7: the mapping is stored
// per local profile, never by directory order). Written by the sync page
// (slice F4) together with syncer::prefs::kEnableLocalSyncBackend; read once
// when the profile's SyncService is built, so a change needs a relaunch (v1).
//
// The ID of the hub-side sync profile this local profile joined: "sp_" and 32
// lowercase hex digits. Empty: Magican sync is off for this profile.
inline constexpr char kSyncProfileIdPref[] = "magican.sync.profile_id";
// Which hub route this profile uses: "local" (the engine on this Mac, over
// loopback with the token handed over browser.sock) or "pipe" (a remote
// engine, over the verified iroh lease). Never inferred, never a URL: the
// transport fails closed rather than trying the other route.
inline constexpr char kSyncRoutePref[] = "magican.sync.route";

// Local-only identity of the owner and authenticated pipe selected for a set.
inline constexpr char kSyncPipeScopePref[] = "magican.sync.pipe_scope";

// Which of the v1 types this profile syncs. Each is independent, default on,
// and unsyncable (design §6: Magican's own settings never travel through
// sync). Applied live while the service is running, and read at the next
// start otherwise. "Settings" is PREFERENCES only. There is no pref for
// passwords, history, or any other never-encrypted type: those stay off
// unless they carry their own explicit opt-in — History via
// syncer::prefs::kMagicanSyncHistory (plus the Nigori policy), Passwords via
// syncer::prefs::kMagicanSyncPasswords (dark PR35: default off, never
// passkeys).
inline constexpr char kSyncBookmarksPref[] = "magican.sync.bookmarks";
inline constexpr char kSyncTabsPref[] = "magican.sync.tabs";
inline constexpr char kSyncPreferencesPref[] = "magican.sync.preferences";

// An exact paired join waiting for an explicit, staged bookmark merge.
inline constexpr char kPairedBookmarkJoinPref[] =
    "magican.sync.paired_bookmark_join";
// Exact join whose bookmark model and completion preferences were committed.
inline constexpr char kCompletedPairedBookmarkJoinPref[] =
    "magican.sync.completed_paired_bookmark_join";
inline constexpr char kResumePairedBookmarkJoinPref[] =
    "magican.sync.resume_paired_bookmark_join";
// Durable until the multi-Workspace join journal is settled. Unlike the
// one-shot bookmark marker, showing Welcome does not consume this marker.
inline constexpr char kResumePairedJoinPlanPref[] =
    "magican.sync.resume_paired_join_plan";

// A fresh sign-in set the workspace switcher created from synced data
// (design profile.html §AU1.profile.PR48): the sync profile the set was
// created from is recorded in kSyncProfileIdPref, but the first apply still
// owes a relaunch (the SyncService is built before these prefs exist) and,
// on a Mac with no sync key for the profile yet, a key made or joined in
// the scoped Settings sync page. The scoped Settings surface reads this to
// offer "Sign in again on this Mac" recovery; it clears the pref once the
// apply has run.
inline constexpr char kFreshSetApplyPendingPref[] =
    "magican.sync.fresh_set_apply_pending";

inline constexpr char kRouteLocal[] = "local";
inline constexpr char kRoutePipe[] = "pipe";

enum class SyncRoute { kLocal, kPipe };

struct SyncPipeScope {
  std::string owner;
  std::string principal;
  std::string origin;
  std::string workspace;
  std::string device;
  std::string server;
  std::string peer;
};

struct SyncSettings {
  std::string sync_profile_id;
  SyncRoute route = SyncRoute::kLocal;
  // Absent only for older configurations which predate scoped joins.
  std::optional<SyncPipeScope> pipe_scope;
};

void RegisterProfilePrefs(user_prefs::PrefRegistrySyncable* registry);

// The user-selectable types left on for this profile (design profile.html
// §4): Bookmarks, Open tabs, Settings (PREFERENCES, which carries the
// syncable theme and Look prefs), and History only when opted in and the
// active Nigori policy encrypts both history types. Passwords only when the
// Magican Passwords opt-in is on (design profile.html §5: website logins
// don't come over unless Passwords sync is on). This set is the Magican
// allowlist: the passphrase glue stages exactly these types and nothing the
// stock selection carries (a stock Sync Everything selection would otherwise
// expand the join to every registered group, Autofill included). The opt-ins
// are the dark PR35 pref (Passwords, default off, never passkeys) and
// kMagicanSyncHistory plus the Nigori policy (History).
syncer::UserSelectableTypeSet SelectedMagicanSyncTypes(
    const PrefService& prefs,
    bool history_encrypted);

// Whether `id` has the shape the hub mints.
bool IsValidSyncProfileId(std::string_view id);

// The profile's Magican sync settings, or nullopt when Magican sync is off or
// the prefs are not valid.
std::optional<SyncSettings> ReadSyncSettings(const PrefService& prefs);

}  // namespace magican::sync

#endif  // CHROME_BROWSER_MAGICAN_SYNC_MAGICAN_SYNC_PREFS_H_
