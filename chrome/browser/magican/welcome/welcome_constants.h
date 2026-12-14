// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_CONSTANTS_H_
#define CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_CONSTANTS_H_

namespace magican::welcome {

inline constexpr char kWelcomeAlias[] = "magican://welcome/";
inline constexpr char kWelcomeHost[] = "magican-welcome";
inline constexpr char kWelcomeUrl[] = "chrome://magican-welcome/";
inline constexpr char kWelcomeImportResumeUrl[] =
    "chrome://magican-welcome/#return-from-import";
inline constexpr char kWelcomeBrandUpdateUrl[] =
    "chrome://magican-welcome/#brand-update";
inline constexpr char kWelcomeDevUrlSwitch[] = "magican-onboarding-dev-url";

}  // namespace magican::welcome

#endif  // CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_CONSTANTS_H_
