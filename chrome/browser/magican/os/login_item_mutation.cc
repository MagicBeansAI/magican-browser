// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/login_item_mutation.h"

#include "base/no_destructor.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_LINUX)
#include <memory>

#include "chrome/browser/magican/os/linux/login_item_mutation_linux.h"
#endif

namespace magican::os {

OsAvailability LoginItemMutation::Availability() const {
  return OsAvailability::kUnsupported;
}

OsResult<void> LoginItemMutation::SetEnabled(bool) {
  return base::unexpected(OsFailure{OsError::kUnsupported, {}});
}

LoginItemMutation& BrowserLoginItemMutation() {
#if BUILDFLAG(IS_LINUX)
  static const base::NoDestructor<std::unique_ptr<LoginItemMutation>> mutation(
      CreateLinuxLoginItemMutation());
  return **mutation;
#else
  static base::NoDestructor<LoginItemMutation> mutation;
  return *mutation;
#endif
}

}  // namespace magican::os
