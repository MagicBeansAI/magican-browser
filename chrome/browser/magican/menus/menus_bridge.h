// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_MENUS_BRIDGE_H_
#define CHROME_BROWSER_MAGICAN_MENUS_MENUS_BRIDGE_H_

#include <string_view>

#include "base/files/file_path.h"
#include "base/values.h"

class Profile;

namespace content {
class BrowserContext;
}  // namespace content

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

// Whether the browser runs with --magican-native-automation, the switch
// P1-core lands in chrome/common/chrome_switches.h. Off by default: no
// native menu items and no native contextual-assist methods.
bool IsNativeAutomationEnabled();

// `<data_root>/run`, the directory that holds browser.sock. The automation
// service sets it when it starts serving, from the same path it binds the
// socket on; it stays empty until then. UI thread.
void SetRunDirectory(const base::FilePath& run_directory);
base::FilePath GetRunDirectory();

// What the menus need from the running automation service. The automation
// host implements it. UI thread.
class AutomationLink {
 public:
  virtual ~AutomationLink() = default;

  // Sends `method` with `params` to every open Magician control connection.
  // Returns false when no connection queued it: none is open, or each is
  // closing or has a full outbound queue.
  virtual bool SendControlEvent(std::string_view method,
                                const base::DictValue& params) = 0;

  // The one profile automation works in (C2's pinned startup profile), or
  // null while it is unloaded. The extension lived in that profile only.
  virtual Profile* GetAutomationProfile() = 0;
};

// Registers the link. It must stay alive until it is cleared with nullptr.
void SetAutomationLink(AutomationLink* link);
AutomationLink* GetAutomationLink();

// Whether `context` is the automation profile. False when automation is not
// running or its profile is unloaded, so callers fail closed. Off-the-record
// profiles are never it.
bool IsAutomationProfile(content::BrowserContext* context);

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_MENUS_BRIDGE_H_
