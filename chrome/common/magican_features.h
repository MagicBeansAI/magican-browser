// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_COMMON_MAGICAN_FEATURES_H_
#define CHROME_COMMON_MAGICAN_FEATURES_H_

#include "base/feature_list.h"

namespace chrome::features {

// Gates Phase 3 browser/UI surfaces (Feed NTP override, Loom/Thread single
// side-panel switch, bundled offline page with Start Magician, Thread binding
// Mojo bridge, Ask-to-Thread routing, tab purposes, and theme mixer). Off by
// default until Phase 3 cutover so Phase 1/2 paths coexist cleanly.
BASE_DECLARE_FEATURE(kMagicanPhase3);

// Retires the Tauri Desktop (ai.magicbeans.magican.desktop) on first run so
// one Magican.app remains: detection, the consent dialog, the owner-marker
// handover and the relaunch guard (chrome/browser/magican/desktop_retire).
// Off by default: the cutover runbook turns it on with P2-12 and the signed
// checkpoint, once the browser owns every Tauri duty. While it is off nothing
// of Desktop is read, changed or asked about. --magican-restore-desktop
// (rollback) works whatever its state.
BASE_DECLARE_FEATURE(kMagicanRetireDesktop);

}  // namespace chrome::features

#endif  // CHROME_COMMON_MAGICAN_FEATURES_H_
