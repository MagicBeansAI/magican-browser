// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETUP_SETUP_CONSTANTS_H_
#define CHROME_BROWSER_MAGICAN_SETUP_SETUP_CONSTANTS_H_

namespace magican::setup {

inline constexpr char kSetupAlias[] = "magican://settings/setup";
inline constexpr char kSetupHost[] = "magican-setup";
inline constexpr char kSetupUrl[] = "chrome://magican-setup/";
// The two runtime setup flows (P4-setup-split), each its own WebUI host and
// command allowlist (C2 review I-1). The checklist above has no runtime
// commands; its #runtime screen only offers these two.
// "Run Magician on this Mac": this Mac is the server.
inline constexpr char kRunSetupHost[] = "magican-run";
inline constexpr char kRunSetupUrl[] = "chrome://magican-run/";
// "Connect to a Magician": this Mac uses a server.
inline constexpr char kConnectSetupHost[] = "magican-connect";
inline constexpr char kConnectSetupUrl[] = "chrome://magican-connect/";
inline constexpr char kSkippedPref[] = "magican.setup.skipped_permissions";
inline constexpr char kPendingPref[] = "magican.setup.pending_verification";

}  // namespace magican::setup

#endif  // CHROME_BROWSER_MAGICAN_SETUP_SETUP_CONSTANTS_H_
