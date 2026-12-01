// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_MENUS_BRIDGE_H_
#define CHROME_BROWSER_MAGICAN_MENUS_MENUS_BRIDGE_H_

#include "base/files/file_path.h"
#include "chrome/browser/magican/common/automation_link.h"

// What the menus need from the browser.sock automation service, without
// depending on it: the automation service depends on this target instead
// (it serves the contextual-assist control methods from here).
namespace magican::menus {

// Browser-to-Magician event on the control connection (contract v1,
// out/contract-browser-sock-v1-draft-P1menus.md). Its params are the
// extension's capture payload key for key and value for value
// (magicutor/extension/notes_capture_menu.js:79-85); only the JSON
// serialisation differs (key order, escaping), which a parser never sees.
inline constexpr char kSaveSelectionToNotesEvent[] =
    "Magican.saveSelectionToNotes";

// The switch, the automation profile and the control connection moved to
// //chrome/browser/magican/common, which the page signals (P1-signals) share.
// The names stay usable here so the menus and the automation host are
// unchanged.
using ::magican::AutomationLink;
using ::magican::GetAutomationLink;
using ::magican::IsAutomationProfile;
using ::magican::IsNativeAutomationEnabled;
using ::magican::SetAutomationLink;

// `<data_root>/run`, the directory that holds browser.sock. The automation
// service sets it when it starts serving, from the same path it binds the
// socket on; it stays empty until then. UI thread.
void SetRunDirectory(const base::FilePath& run_directory);
base::FilePath GetRunDirectory();

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_MENUS_BRIDGE_H_
