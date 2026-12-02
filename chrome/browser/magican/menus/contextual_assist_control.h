// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_CONTEXTUAL_ASSIST_CONTROL_H_
#define CHROME_BROWSER_MAGICAN_MENUS_CONTEXTUAL_ASSIST_CONTROL_H_

#include <optional>
#include <string>

#include "base/functional/callback.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/common/contextual_assist_target.h"

class Profile;

// The two contextual-assist methods Magician calls on its browser.sock
// control connection (contract v1, out/contract-browser-sock-v1-draft-
// P1menus.md). They answer what the extension's bridge actions answered, key
// for key, so Magicutor's contextual_assist.rs only changes its route.
namespace magican::menus {

// The result object, or an error message for a JSON-RPC error.
using ControlResult = base::expected<base::DictValue, std::string>;
using ControlResultCallback = base::OnceCallback<void(ControlResult)>;

// Both look only at windows of `profile`, the automation profile: the
// extension lived in one profile, and tabs.query saw no other. A null
// profile (unloaded) sees no tab.

// Magican.probeContextualAssist {}: the extension's probe_contextual_assist
// (contextual_assist_background.js:83-135). UI thread.
void ProbeContextualAssist(Profile* profile, ControlResultCallback callback);

// Captures the verified foreground document. An absent target requests the
// current active tab; an explicit target never falls back to a different tab.
// UI thread.
// Recheck the same Gap 7 admission for a writing action that needs only text.
bool HasCurrentContextualAssistProbe(
    Profile* profile,
    const ContextualAssistCaptureTarget& requested);

void CaptureContextualAssistTab(
    Profile* profile,
    std::optional<ContextualAssistCaptureTarget> target,
    ControlResultCallback callback);

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_CONTEXTUAL_ASSIST_CONTROL_H_
