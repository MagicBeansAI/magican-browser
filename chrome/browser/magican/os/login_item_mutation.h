// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LOGIN_ITEM_MUTATION_H_
#define CHROME_BROWSER_MAGICAN_OS_LOGIN_ITEM_MUTATION_H_

#include <cstdint>

#include "build/build_config.h"
#include "chrome/browser/magican/os/os_capability.h"

namespace magican::os {

// Turns "start Magican when I log in" on or off. Kept out of the LoginItem
// read interface. Setup and Settings reconcile a user's choice here.
class LoginItemMutation {
 public:
  virtual ~LoginItemMutation() = default;
  virtual OsAvailability Availability() const;
  // May block: call it where blocking is allowed. Idempotent.
  virtual OsResult<void> SetEnabled(bool enabled);
};

// Linux writes an XDG autostart entry. macOS manages the browser app's login
// item separately from the runtime's LaunchAgent.
LoginItemMutation& BrowserLoginItemMutation();

#if BUILDFLAG(IS_MAC)
// Retirement reports the moment the exact-path hidden entry is added.
void NoteMacLoginItemAdopted();
uint64_t MacLoginItemAdoptionGeneration();
#endif

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LOGIN_ITEM_MUTATION_H_
