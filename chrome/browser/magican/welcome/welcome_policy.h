// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_POLICY_H_
#define CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_POLICY_H_

class GURL;
class PrefRegistrySimple;
class PrefService;

namespace magican::welcome {

void RegisterWelcomePrefs(PrefRegistrySimple& registry);
void QueueFirstRunWelcome(PrefService& prefs);
bool HasPendingWelcome(const PrefService& prefs);
void MarkWelcomeShown(PrefService& prefs);

bool IsIsolatedWelcomePreviewUrl(const GURL& preview, const GURL& live_ui);

}  // namespace magican::welcome

#endif  // CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_POLICY_H_
