// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_POLICY_H_
#define CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_POLICY_H_

#include <optional>
#include <string_view>

#include "url/gurl.h"

class PrefRegistrySimple;
class PrefService;

namespace base {
class CommandLine;
}

namespace magican::welcome {

void RegisterWelcomePrefs(PrefRegistrySimple& registry);
void RegisterWelcomeLocalStatePrefs(PrefRegistrySimple& registry);
// Record a version/build baseline and retain a later update until acknowledged.
void PrepareBrandUpdate(PrefService& prefs,
                        std::string_view version,
                        std::string_view build_id);
void PrepareBrandUpdate(PrefService& prefs,
                        PrefService& local_state,
                        std::string_view version,
                        std::string_view build_id);
bool HasPendingBrandUpdate(const PrefService& prefs);
void CompleteBrandUpdate(PrefService& prefs);
// Admits the launch reveal once in this browser process. The latch resets on
// the next app launch; packaged Welcome surfaces call this before playing it.
bool ClaimBrandLaunchReveal();
bool AllowsWelcomeOnStartup(const base::CommandLine& command_line);
bool HasPendingWelcomeImportRelaunch(const PrefService& prefs);
void SetPendingWelcomeImportRelaunch(PrefService& prefs, bool pending);

// Only the packaged Welcome Finish action reads this and clears it after
// opening the first-days tab. A regular New Tab can open during Welcome.
std::optional<GURL> PendingFirstDaysFeed(const PrefService& prefs);
bool ConsumeNewDesktopLite(PrefService& prefs);

// The automatic display marker belongs to the profile. An explicit force
// switch can override it once in this browser process.
class FirstRunWelcomePolicy {
 public:
  void Prepare(PrefService& prefs,
               const base::CommandLine& command_line,
               bool is_first_run);
  bool HandlesFirstRun(const PrefService& prefs,
                       const base::CommandLine& command_line) const;
  bool ShouldShow(const PrefService& prefs,
                  const base::CommandLine& command_line) const;
  void MarkShown(PrefService& prefs, const base::CommandLine& command_line);

 private:
  bool forced_display_shown_ = false;
};

// A packaged Welcome user gesture may open one of these browser destinations.
// New Tab closes Welcome, including the finish URL whose only extra is the
// import-browser ref. The checklist, harness settings, and import stay
// beside it. Every other URL is rejected.
struct WelcomeBrowserLink {
  GURL destination;
  bool closes_welcome = false;
};

std::optional<WelcomeBrowserLink> AdmittedWelcomeBrowserLink(
    const GURL& target,
    const GURL& harness_settings);

bool IsIsolatedWelcomePreviewUrl(const GURL& preview, const GURL& live_ui);

}  // namespace magican::welcome

#endif  // CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_POLICY_H_
