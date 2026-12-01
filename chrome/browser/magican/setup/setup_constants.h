// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETUP_SETUP_CONSTANTS_H_
#define CHROME_BROWSER_MAGICAN_SETUP_SETUP_CONSTANTS_H_

namespace magican::setup {

inline constexpr char kSetupAlias[] = "magican://settings/setup";
inline constexpr char kSetupHost[] = "magican-setup";
inline constexpr char kSetupUrl[] = "chrome://magican-setup/";
inline constexpr char kSkippedPref[] = "magican.setup.skipped_permissions";
inline constexpr char kPendingPref[] = "magican.setup.pending_verification";

}  // namespace magican::setup

#endif  // CHROME_BROWSER_MAGICAN_SETUP_SETUP_CONSTANTS_H_
