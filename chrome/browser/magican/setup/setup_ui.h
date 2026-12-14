// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETUP_SETUP_UI_H_
#define CHROME_BROWSER_MAGICAN_SETUP_SETUP_UI_H_

#include <string>

#include "base/memory/weak_ptr.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/os/permission_status.h"
#include "chrome/browser/magican/setup/setup_shared.h"
#include "content/public/browser/web_ui_controller.h"
#include "content/public/browser/webui_config.h"

class Profile;

namespace magican::setup {

class SetupUI : public content::WebUIController {
 public:
  explicit SetupUI(content::WebUI* web_ui);
  ~SetupUI() override;

 private:
  enum class Action {
    kStatus,
    kOpenSettings,
    kProbe,
    kRequestPermission,
    kRelaunch,
    kSkip
  };

  void Handle(Action action, const base::ListValue& args);
  // The #runtime screen's choice: ["run"] or ["connect"], after a click.
  // Navigates this tab to that flow's page.
  void HandleOpenRuntimeFlow(const base::ListValue& args);
  void ReadStatus();
  void FinishProbe(std::string row, std::string status);
  void Reply(base::DictValue status);
  void Relaunch();
#if BUILDFLAG(IS_LINUX)
  // The reply to an explicit request (setup_ui_linux.cc): says what happened,
  // then re-reads every row.
  void FinishRequest(std::string row,
                     os::OsResult<os::PermissionGrant> grant);
  // The start-at-login button's reply: says what happened, then re-reads.
  void FinishLoginItemToggle(std::string message);
#endif

  bool busy_ = false;
  std::string message_;
  std::string messages_status_ = "unknown";
  base::WeakPtrFactory<SetupUI> weak_factory_{this};
};

class SetupUIConfig : public content::DefaultWebUIConfig<SetupUI> {
 public:
  SetupUIConfig();
  bool IsWebUIEnabled(content::BrowserContext* context) override;
};

#if BUILDFLAG(IS_MAC)
// The runtime setup flows (P4-setup-split): the same three built-in
// resources as the checklist, on their own host, with their own
// LifecycleMessageHandler allowlist and placements (C2 review I-1).
class RuntimeSetupUI : public content::WebUIController {
 public:
  enum class Flow { kRun, kConnect };

  RuntimeSetupUI(content::WebUI* web_ui, Flow flow);
  ~RuntimeSetupUI() override;

 private:
  // Connect's pairing and route choice go through the profile's
  // EdgeService, as chrome://magican-edge does (C2 review I-1, I-2): never
  // the lifecycle allowlist, and the page sees only GetPublicEdgeStatus,
  // which holds no credential.
  enum class EdgeAction { kOpenDevices, kConfirm, kCancel, kHttps, kPeer };

  // "edgeStatus", no arguments: answers magicanEdgeStatus(status).
  void HandleEdgeStatus(const base::ListValue& args);
  // "edgeOpenDevices", "edgeConfirm", "edgeCancel", "edgeHttps",
  // "edgePeer", no arguments, each after a click.
  void HandleEdgeAction(EdgeAction action, const base::ListValue& args);
  void SendEdgeStatus();
};

// chrome://magican-run: "Run Magician on this Mac".
class RunSetupUI : public RuntimeSetupUI {
 public:
  explicit RunSetupUI(content::WebUI* web_ui);
};

// chrome://magican-connect: "Connect to a Magician".
class ConnectSetupUI : public RuntimeSetupUI {
 public:
  explicit ConnectSetupUI(content::WebUI* web_ui);
};

class RunSetupUIConfig : public content::DefaultWebUIConfig<RunSetupUI> {
 public:
  RunSetupUIConfig();
  bool IsWebUIEnabled(content::BrowserContext* context) override;
};

class ConnectSetupUIConfig
    : public content::DefaultWebUIConfig<ConnectSetupUI> {
 public:
  ConnectSetupUIConfig();
  bool IsWebUIEnabled(content::BrowserContext* context) override;
};

#endif  // BUILDFLAG(IS_MAC)

}  // namespace magican::setup

#endif  // CHROME_BROWSER_MAGICAN_SETUP_SETUP_UI_H_
