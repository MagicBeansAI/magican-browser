// Copyright 2015 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_COMMON_CHROME_ISOLATED_WORLD_IDS_H_
#define CHROME_COMMON_CHROME_ISOLATED_WORLD_IDS_H_

#include "build/build_config.h"
#include "content/public/common/isolated_world_ids.h"
// LINT.IfChange
// When changing this file, ChromeIsolatedWorldIds.java must be updated as well.
enum ChromeIsolatedWorldIDs {
  // Isolated world ID for Chrome Translate.
  ISOLATED_WORLD_ID_TRANSLATE = content::ISOLATED_WORLD_ID_CONTENT_END + 1,

  // Isolated world ID for Indigo.
  ISOLATED_WORLD_ID_INDIGO,

  // Isolated world ID for internal Chrome features.
  ISOLATED_WORLD_ID_CHROME_INTERNAL,

#if BUILDFLAG(IS_MAC)
  // Isolated world ID for AppleScript.
  ISOLATED_WORLD_ID_APPLESCRIPT,
#endif  // BUILDFLAG(IS_MAC)

#if !BUILDFLAG(IS_ANDROID)
  // Isolated world ID for Magican's page signals: the ambient browsing and
  // WhatsApp call scripts the Magican extension ran as content scripts.
  ISOLATED_WORLD_ID_MAGICAN_PAGE_SIGNALS,
  ISOLATED_WORLD_ID_MAGICAN_OVERLAY,
#endif  // !BUILDFLAG(IS_ANDROID)

  // Numbers for isolated worlds for extensions are set in
  // extensions/renderer/script_injection.cc, and are are greater than or equal
  // to this number.
  ISOLATED_WORLD_ID_EXTENSIONS
};
// LINT.ThenChange(//chrome/android/java/src/org/chromium/chrome/browser/common/ChromeIsolatedWorldIds.java)

#if !BUILDFLAG(IS_ANDROID)
// The page-signals world's stable name and origin. The automation bridge's
// WorldGuard and the V8 inspector predicate hide this world from lanes, as
// they hide extension worlds (contract browser.sock v1 §7.2, §14).
inline constexpr char kMagicanPageSignalsWorldName[] = "MagicanPageSignals";
inline constexpr char kMagicanPageSignalsWorldOrigin[] =
    "chrome-untrusted://magican-page-signals";

inline constexpr char kMagicanOverlayWorldName[] = "MagicanAutomationOverlay";
inline constexpr char kMagicanOverlayWorldOrigin[] =
    "chrome-untrusted://magican-automation-overlay";
#endif  // !BUILDFLAG(IS_ANDROID)

#endif  // CHROME_COMMON_CHROME_ISOLATED_WORLD_IDS_H_
