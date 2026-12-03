// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LOGIN_ITEM_MUTATION_H_
#define CHROME_BROWSER_MAGICAN_OS_LOGIN_ITEM_MUTATION_H_

#include "chrome/browser/magican/os/os_capability.h"

namespace magican::os {

// Turns "start Magican when I log in" on or off. Kept out of the LoginItem
// read interface and behind its own visibility-restricted target (P7-linux
// L11, approved by C1 on 4 Dec): only setup and the shell's settings reach
// it, each after a user's click.
class LoginItemMutation {
 public:
  virtual ~LoginItemMutation() = default;
  virtual OsAvailability Availability() const;
  // May block: call it where blocking is allowed. Idempotent.
  virtual OsResult<void> SetEnabled(bool enabled);
};

// This platform's mutation. Linux writes an XDG autostart entry. Elsewhere it
// is unsupported by default: on macOS the runtime's own installers own the
// LaunchAgent.
LoginItemMutation& BrowserLoginItemMutation();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LOGIN_ITEM_MUTATION_H_
