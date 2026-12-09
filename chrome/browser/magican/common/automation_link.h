// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_COMMON_AUTOMATION_LINK_H_
#define CHROME_BROWSER_MAGICAN_COMMON_AUTOMATION_LINK_H_

#include <string_view>

#include "base/values.h"

class Profile;

namespace content {
class BrowserContext;
class WebContents;
}  // namespace content

namespace magican {

// Whether in-browser automation is on: chrome::features::
// kMagicanNativeAutomation (chrome/common/magican_features.h). On by default
// in v1; --disable-features=MagicanNativeAutomation is the kill switch, and
// then no native duty starts.
bool IsNativeAutomationEnabled();

// What Magican's browser features need from the running automation service.
// The automation host implements it. UI thread.
class AutomationLink {
 public:
  virtual ~AutomationLink() = default;

  // Sends `method` with `params` to every open Magician control connection.
  // Returns false when none is open, so nothing was sent.
  virtual bool SendControlEvent(std::string_view method,
                                const base::DictValue& params) = 0;

  // The one profile automation works in (C2's pinned startup profile), or
  // null while it is unloaded. The extension lived in that profile only.
  virtual Profile* GetAutomationProfile() = 0;

  // Whether a verified Magician control session completed hello. UI thread.
  virtual bool HasVerifiedControlConnection() const;

  // Whether a live automation lane owns the exact contents.
  virtual bool OwnsTab(content::WebContents& contents) const;
};

// Registers the link. It must stay alive until it is cleared with nullptr.
void SetAutomationLink(AutomationLink* link);
AutomationLink* GetAutomationLink();

// Records whether normal macOS peer verification requires a signed build.
// UI thread. A skipped or busy startup does not imply a signing failure.
void SetAutomationNeedsSignedBuild(bool needs_signed_build);
bool AutomationNeedsSignedBuild();

// Whether `context` is the automation profile. False when automation is not
// running or its profile is unloaded, so callers fail closed. Off-the-record
// profiles are never it.
bool IsAutomationProfile(content::BrowserContext* context);

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_COMMON_AUTOMATION_LINK_H_
