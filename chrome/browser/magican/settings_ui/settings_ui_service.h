// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_UI_SETTINGS_UI_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_UI_SETTINGS_UI_SERVICE_H_

#include <optional>
#include <string_view>

#include "base/functional/callback_forward.h"
#include "base/unguessable_token.h"
#include "base/values.h"

class GURL;

namespace content {
class RenderFrameHost;
}

namespace magican::settings_ui {

inline constexpr char kSettingsHost[] = "magican-settings";
inline constexpr char kSettingsUrl[] = "chrome://magican-settings/";
inline constexpr char kSettingsInvokeMessage[] = "magicanInvoke";

enum class SettingsSurface {
  kThisMac,
  kServerSettings,
  kLocalLogin,
  kSetup,
  kWelcomeResume,
  kRunSetup,
  kHud,
  kDropLite,
  kLoomConversation,
  kPanelSearchConversation,
  kWorkspace,
  kWorkspaceIdentityOnly,
  kHostedWorkspaceProduct,
  kWorkspaceMenu,
  kTapeKeepSheet,
  kVibeDevTerminal,
  kVoiceSettings,
  // A packaged /loom page in a window with no workspace session. It may only
  // ask the window to open its native Loom rail (`openLoomRoom`).
  kLoomHandoff,
};

bool IsPackagedVoiceSettingsFrame(content::RenderFrameHost& frame);

// A packaged top-level tab may ask which source owns its API authority.
bool IsPackagedWorkspaceIdentityFrame(content::RenderFrameHost& frame);
base::DictValue ReadPackagedWorkspaceIdentity(content::RenderFrameHost& frame);

std::optional<SettingsSurface> GetSettingsSurface(
    content::RenderFrameHost& frame);

// Identifies the immutable window that admitted this document. A tab moved
// between two window authorities may not carry an admitted document across.
std::optional<base::UnguessableToken> WorkspaceDocumentKey(
    content::RenderFrameHost& frame);

// Structural check only. The document service additionally checks the browser
// origin, document identity, and the current selected engine's connectivity.
bool IsServerSettingsUrl(const GURL& url);
void CheckServerSettingsOrigin(content::RenderFrameHost& frame,
                               base::OnceCallback<void(bool)> reply);
bool IsLocalSettingsUrl(const GURL& url);
bool IsActiveRegularPrimaryFrame(content::RenderFrameHost& frame);

using SettingsReply = base::OnceCallback<void(base::DictValue)>;

bool IsHostedWorkspaceProductFrame(content::RenderFrameHost& frame);
void AdmitHostedWorkspaceProductDocument(content::RenderFrameHost& frame);
void RunHostedWorkspaceProductCommand(content::RenderFrameHost& frame,
                                      std::string_view command,
                                      const base::DictValue& args,
                                      SettingsReply reply);

bool IsPairedProductFrame(content::RenderFrameHost& frame);

void RunPairedProductWindowCommand(content::RenderFrameHost& frame,
                                   std::string_view command,
                                   const base::DictValue& args,
                                   SettingsReply reply);

// The caller supplies the admitted frame. The command dispatcher owns the
// closed operation list, selected origin and transient activation check.
void RunSettingsUiCommand(content::RenderFrameHost& frame,
                          std::string_view command,
                          base::DictValue args,
                          SettingsReply reply);

base::DictValue SettingsUiError(std::string_view error);

}  // namespace magican::settings_ui

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_UI_SETTINGS_UI_SERVICE_H_
