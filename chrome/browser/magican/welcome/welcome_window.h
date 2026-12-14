// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_WINDOW_H_
#define CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_WINDOW_H_

class Profile;

namespace base {
class CommandLine;
}

namespace content {
class NavigationThrottleRegistry;
class WebContents;
}  // namespace content

namespace magican::welcome {

// A profile owns at most one Welcome window. Settings may reopen it after the
// native first-run sentinel stops automatic display.
void ShowWelcomeWindow(Profile& profile);
// Reopens packaged Welcome from a browser-owned setup action.
bool ResumePackagedWelcomeWindow(Profile& profile);
// Focus an existing packaged window without opening or restarting Welcome.
void FocusWelcomeWindow(Profile& profile);
// Acknowledges and closes only the active packaged update reveal.
bool IsAdmittedBrandUpdateWindow(content::WebContents& contents);
void CompleteBrandUpdateWindow(content::WebContents& contents);
// Preserve a packaged Welcome continuation across Safari's browser restart.
void PrepareWelcomeImportRelaunch(Profile& profile);
void ResumeWelcomeAfterImport(Profile& profile);
// Records the sentinel decision before background startup can return.
void PrepareFirstRunWelcome(Profile& profile,
                            const base::CommandLine& command_line,
                            bool is_first_run);
bool HandlesStartupFirstRun(Profile& profile,
                            const base::CommandLine& command_line,
                            bool allow_dev_preview);
void MaybeShowWelcomeOnStartup(Profile& profile,
                               const base::CommandLine& command_line,
                               bool allow_dev_preview);
void MaybeShowWelcomeForNativeWindow(Profile& profile);

// Both loader and loaderless navigations in the dedicated WebContents are
// checked. Ordinary tabs are unaffected.
void MaybeAddWelcomeNavigationThrottle(
    content::NavigationThrottleRegistry& registry);

// Preview URLs served by the dev server never have the packaged bridge.
bool IsPackagedWelcomeWindow(content::WebContents& contents);
bool IsWelcomePreviewWindow(content::WebContents& contents);

}  // namespace magican::welcome

#endif  // CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_WINDOW_H_
