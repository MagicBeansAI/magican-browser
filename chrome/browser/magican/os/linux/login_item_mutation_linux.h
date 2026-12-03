// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_LOGIN_ITEM_MUTATION_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_LOGIN_ITEM_MUTATION_LINUX_H_

#include <memory>

#include "chrome/browser/magican/os/login_item_mutation.h"

namespace magican::os {

// Writes or removes the XDG autostart entry (login_item_linux.h). Part of the
// login_item_mutation target, so only its visible callers reach it.
std::unique_ptr<LoginItemMutation> CreateLinuxLoginItemMutation();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_LOGIN_ITEM_MUTATION_LINUX_H_
