// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/login_item_mutation_linux.h"

#include <memory>
#include <string>

#include "base/files/file_path.h"
#include "base/threading/scoped_blocking_call.h"
#include "chrome/browser/magican/os/linux/login_item_linux.h"
#include "chrome/common/auto_start_linux.h"

namespace magican::os {

namespace {

class LinuxLoginItemMutation final : public LoginItemMutation {
 public:
  OsAvailability Availability() const override {
    return OsAvailability::kSupported;
  }

  OsResult<void> SetEnabled(bool enabled) override {
    base::ScopedBlockingCall blocking(FROM_HERE,
                                      base::BlockingType::MAY_BLOCK);
    if (enabled) {
      // Always rewritten, so an entry GNOME marked Hidden or disabled is
      // replaced by a plain one rather than left off.
      if (!AutoStart::AddApplication(kAutostartFileName, "Magican",
                                     kAutostartCommand,
                                     /*is_terminal_app=*/false)) {
        return base::unexpected(OsFailure{
            OsError::kFailed, "Could not write the autostart entry"});
      }
      return {};
    }
    // Removing a file that is not there succeeds: that already is "off".
    if (!AutoStart::Remove(kAutostartFileName)) {
      return base::unexpected(OsFailure{
          OsError::kFailed, "Could not remove the autostart entry"});
    }
    return {};
  }
};

}  // namespace

std::unique_ptr<LoginItemMutation> CreateLinuxLoginItemMutation() {
  return std::make_unique<LinuxLoginItemMutation>();
}

}  // namespace magican::os
