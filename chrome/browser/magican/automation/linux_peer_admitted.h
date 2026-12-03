// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_LINUX_PEER_ADMITTED_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_LINUX_PEER_ADMITTED_H_

#include <array>

#include "chrome/browser/magican/common/linux_peer_rules.h"

namespace magican::automation {

// The binaries browser.sock admits on Linux (P5-headless S2), in the shared
// peer rules' terms (//chrome/browser/magican/common:linux_peer). Fixed at
// build time: a launcher's flags or environment cannot widen it. The server
// image installs both root-owned (Dockerfile, P5-headless S4).
inline constexpr auto kLinuxAdmittedBinaries =
    std::to_array<::magican::linux_peer::AdmittedBinary>({
        ::magican::linux_peer::kMagicianBinary,
        ::magican::linux_peer::kAgentBrowserBinary,
    });

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_LINUX_PEER_ADMITTED_H_
