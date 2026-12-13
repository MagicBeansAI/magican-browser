// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_CONTEXTUAL_ASSIST_CONTROL_H_
#define CHROME_BROWSER_MAGICAN_MENUS_CONTEXTUAL_ASSIST_CONTROL_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/common/contextual_assist_target.h"
#include "ui/gfx/geometry/rect.h"

class Profile;

namespace content {
class RenderFrameHost;
class WebContents;
}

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

// UI thread. True only when `body` is still the foreground document the
// latest probe admitted. A later navigation, tab change, or probe is false.
bool AssistAdmissionCurrent(const base::DictValue& body);

// Records the clicked document and the browser-produced menu context while
// the browser has strict focus. The host open may redeem the token once.
// Both calls are on the browser UI sequence.
std::optional<std::string> PrepareContextualAssistMenuProbe(
    content::RenderFrameHost& frame,
    const base::DictValue& menu_context);
// The callback receives the browser-owned surface context, Generate probe,
// and a publication closure for the matching successful helper reply.
bool AdmitContextualAssistMenuProbe(
    Profile* profile,
    std::string_view token,
    base::FunctionRef<bool(base::DictValue, base::DictValue,
                           base::OnceClosure)> admit);

// Retry from the admitted foreground document without retaining the earlier
// selection. Delivery must still be fenced after the UI-sequence sample.
using MenuRetryCallback =
    base::OnceCallback<void(std::optional<base::DictValue>,
                            base::RepeatingCallback<bool()>)>;
void RetryContextualAssistMenuProbe(
    Profile* profile,
    const ContextualAssistCaptureTarget& requested,
    bool editable,
    base::RepeatingCallback<bool()> is_current,
    MenuRetryCallback callback);

// Recheck the same Gap 7 admission for a writing action that needs only text.
bool HasCurrentContextualAssistProbe(
    Profile* profile,
    const ContextualAssistCaptureTarget& requested);

// Routes a confirmed save only while the original Assist source is current.
void NotifyContextualAssistExcerptSaved(
    Profile* profile,
    const ContextualAssistCaptureTarget& source,
    const std::string& excerpt_id);
// Generic context menu and selection toolbar share this proof. The matching
// verified control notification only completes a still-current foreground
// document; the Notifiers reader also verifies its own scoped Feed item.
bool TrackSelectionSaveReceipt(content::RenderFrameHost& frame,
                               const std::string& capture_id,
                               const std::string& text);
void CompleteSelectionSaveReceipt(const std::string& capture_id);
base::CallbackListSubscription ObserveContextualAssistExcerptSaves(
    base::RepeatingCallback<void(content::WebContents*, int32_t,
                                 const std::string&,
                                 const std::optional<gfx::Rect>&,
                                 bool require_scoped_drop)> observer);

// Captures the verified foreground tab. An explicit target never falls back
// to a different tab. UI thread.
void CaptureContextualAssistTab(
    Profile* profile,
    std::optional<ContextualAssistCaptureTarget> target,
    ControlResultCallback callback);

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_CONTEXTUAL_ASSIST_CONTROL_H_
