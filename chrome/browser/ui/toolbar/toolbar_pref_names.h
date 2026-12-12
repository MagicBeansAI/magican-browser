// Copyright 2023 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_TOOLBAR_TOOLBAR_PREF_NAMES_H_
#define CHROME_BROWSER_UI_TOOLBAR_TOOLBAR_PREF_NAMES_H_

namespace user_prefs {
class PrefRegistrySyncable;
}

namespace prefs {

// A preference that tracks actions pinned to the toolbar. This is a list.
// The actions are stored by ID.
inline constexpr char kPinnedActions[] = "toolbar.pinned_actions";
// Indicates whether the search companion pin state pref has been migrated to
// the new toolbar container.
inline constexpr char kPinnedSearchCompanionMigrationComplete[] =
    "toolbar.pinned_search_companion_migration_complete";

// Indicates whether the Chrome Labs pin state pref has been migrated to
// the new toolbar container.
inline constexpr char kPinnedChromeLabsMigrationComplete[] =
    "toolbar.pinned_chrome_labs_migration_complete";

// Indicates whether the Cast pin state pref has been migrated to
// the new toolbar container.
inline constexpr char kPinnedCastMigrationComplete[] =
    "toolbar.pinned_cast_migration_complete";

// Indicates whether tabs from other devices side panel has been auto-pinned.
inline constexpr char kTabsFromOtherDevicesAutoPinnedMigration[] =
    "toolbar.tabs_from_other_devices_auto_pinned_migration";

// Indicates whether the TTC toolbar button has been auto-pinned for existing
// profiles.
inline constexpr char kTtcAutoPinnedMigration[] =
    "toolbar.ttc_auto_pinned_migration";

// Magican: whether the Thread toggle has been auto-pinned for profiles that
// existed before it was pinned by default. Not synced: the action exists only
// in Magican.
inline constexpr char kMagicanThreadAutoPinnedMigration[] =
    "toolbar.magican_thread_auto_pinned_migration";

// Magican: whether the pinned Thread toggle has been retired for a profile
// that had it auto-pinned, once the floor bar replaces it. Not synced.
inline constexpr char kMagicanThreadRetiredMigration[] =
    "toolbar.magican_thread_retired_migration";

}  // namespace prefs

namespace toolbar {

// Registers user preferences related to the toolbar.
void RegisterProfilePrefs(user_prefs::PrefRegistrySyncable* registry);

// Magican: whether the Thread side-panel toggle is pinned by default (the
// fused UI and native automation are both on).
bool MagicanThreadPinnedByDefault();

// Magican: the floor bar's conversation row replaces the Thread toolbar
// button (AU1.shell.R4), so the button is neither pinned by default nor kept
// pinned for a profile that was auto-pinned. The Thread side panel itself and
// its menu entry stay until the sole-composer routing retires them (R5).
bool MagicanThreadButtonRetired();

}  // namespace toolbar

#endif  // CHROME_BROWSER_UI_TOOLBAR_TOOLBAR_PREF_NAMES_H_
