// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_COMMON_MAGICAN_FEATURES_H_
#define CHROME_COMMON_MAGICAN_FEATURES_H_

#include "base/feature_list.h"

namespace chrome::features {

inline constexpr int kMagicanMinimumSplitWidth = 900;

// Gates Phase 3 browser/UI surfaces (Feed NTP override, Loom/Thread single
// side-panel switch, bundled offline page, Thread binding Mojo bridge,
// Ask-to-Thread routing, tab purposes, and theme mixer). On by default: v1
// ships the fused UI (user, 3 Dec). It stays a kill switch:
// --disable-features=MagicanPhase3 restores the Phase 1/2 surfaces.
BASE_DECLARE_FEATURE(kMagicanPhase3);

// Opt-in rollout of the packaged Everyday Magic Feed and Ear hosts.
BASE_DECLARE_FEATURE(kMagicanEverydayMagic);
BASE_DECLARE_FEATURE(kMagicanEverydayMagicFrames);

// In-browser automation: the browser.sock client and the Phase 1 features
// that replaced the Magican extension (side panel, menus, page signals, the
// omnibox verbs). On by default in v1 (user, 3 Dec). It stays a kill switch:
// --disable-features=MagicanNativeAutomation turns every native duty off, and
// the legacy --magican-native-automation switch no longer overrides it.
BASE_DECLARE_FEATURE(kMagicanNativeAutomation);

// Chromium's own AI context-menu features are disabled for Magican in
// chrome/browser/magican/ai_overrides. A command-line override still wins.

// Retires the Tauri Desktop (ai.magicbeans.magican.desktop) on first run so
// one Magican.app remains: detection, the consent dialog, the owner-marker
// handover and the relaunch guard (chrome/browser/magican/desktop_retire).
// Off by default: the cutover runbook turns it on with P2-12 and the signed
// checkpoint, once the browser owns every Tauri duty. While it is off nothing
// of Desktop is read, changed or asked about.
BASE_DECLARE_FEATURE(kMagicanRetireDesktop);

// Switch off the browser-owned update checks and installs. Release feed
// configuration is a separate gate for app updates.
BASE_DECLARE_FEATURE(kMagicanSelfUpdate);

// Uses the window-owned leading Loom rail when the host is available.
BASE_DECLARE_FEATURE(kMagicanLeftLoom);
// The window-owned address and composer surface.
BASE_DECLARE_FEATURE(kMagicanComposerBar);
BASE_DECLARE_FEATURE(kMagicanVibeDevModePolicy);
BASE_DECLARE_FEATURE(kMagicanVibeDevTerminalKeys);
// Window-owned packaged notifications overlay.
BASE_DECLARE_FEATURE(kMagicanNotifiers);
// Mac quick-box rollout is independent of the docked address bar.
BASE_DECLARE_FEATURE(kMagicanComposerPanel);
bool IsMagicanComposerPanelEnabled();
BASE_DECLARE_FEATURE(kMagicanThemePicker);
// The workspace-aware packaged API client ships before enabling this cutover.
BASE_DECLARE_FEATURE(kMagicanWorkspaces);
BASE_DECLARE_FEATURE(kMagicanWorkspaceMenu);
BASE_DECLARE_FEATURE(kMagicanWorkspaceSettingsRoutes);

}  // namespace chrome::features

#endif  // CHROME_COMMON_MAGICAN_FEATURES_H_
