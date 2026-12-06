// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/login_item_mutation.h"

#import <Foundation/Foundation.h>
#import <ServiceManagement/ServiceManagement.h>

#include <atomic>
#include <memory>

#include "base/apple/foundation_util.h"
#include "base/files/file_path.h"
#include "base/mac/mac_util.h"
#include "base/threading/scoped_blocking_call.h"

namespace magican::os {
namespace {

std::atomic<uint64_t> g_login_item_adoption_generation{0};

bool IsMagicanApp() {
  return [NSBundle.mainBundle.bundleIdentifier
      isEqualToString:@"ai.magicbeans.magican"];
}

bool Registered(SMAppServiceStatus status) {
  return status == SMAppServiceStatusEnabled ||
         status == SMAppServiceStatusRequiresApproval;
}

class MacLoginItemMutation final : public LoginItemMutation {
 public:
  OsAvailability Availability() const override {
    return IsMagicanApp() ? OsAvailability::kSupported
                          : OsAvailability::kUnsupported;
  }

  OsResult<void> SetEnabled(bool enabled) override {
    base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
    if (!IsMagicanApp()) {
      return base::unexpected(OsFailure{OsError::kUnsupported, {}});
    }
    const auto bundle =
        base::apple::NSStringToFilePath(NSBundle.mainBundle.bundlePath);
    if (!bundle.IsAbsolute()) {
      return base::unexpected(OsFailure{OsError::kUnavailable, {}});
    }
    SMAppService* service = SMAppService.mainAppService;
    const bool registered = Registered(service.status);
    if (!enabled) {
      const bool removed_modern =
          !registered || [service unregisterAndReturnError:nil];
      const bool removed_adopted = base::mac::RemoveLoginItemForPath(bundle);
      if (removed_modern && removed_adopted) {
        return {};
      }
    } else if (const auto adopted = base::mac::HasLoginItemForPath(bundle)) {
      // Retirement can already have adopted the login item as a hidden launch.
      // Retain it and avoid starting two copies.
      if (*adopted ? (!registered || [service unregisterAndReturnError:nil])
                   : (registered || [service registerAndReturnError:nil])) {
        return {};
      }
    } else if (registered) {
      return {};
    }
    return base::unexpected(OsFailure{OsError::kFailed, {}});
  }
};

}  // namespace

void NoteMacLoginItemAdopted() {
  g_login_item_adoption_generation.fetch_add(1, std::memory_order_release);
}

uint64_t MacLoginItemAdoptionGeneration() {
  return g_login_item_adoption_generation.load(std::memory_order_acquire);
}

std::unique_ptr<LoginItemMutation> CreateMacLoginItemMutation() {
  return std::make_unique<MacLoginItemMutation>();
}

}  // namespace magican::os
