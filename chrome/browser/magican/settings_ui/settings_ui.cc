// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/settings_ui.h"

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/weak_ptr.h"
#include "base/values.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/runtime/lifecycle_message_handler.h"
#include "chrome/browser/magican/settings_ui/settings_ui_service.h"
#include "chrome/browser/magican/settings_ui/sync_settings_handler.h"
#include "chrome/browser/magican/theme/magican_theme_document.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/pref_names.h"
#include "chrome/grit/browser_resources.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_data_source.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "content/public/common/url_constants.h"
#include "services/network/public/mojom/content_security_policy.mojom.h"
#include "url/gurl.h"

#if defined(MAGICAN_WITH_THIS_MAC_SETTINGS)
#include "chrome/browser/magican/settings_ui/this_mac_bundle.h"
#endif

namespace magican::settings_ui {
namespace {

constexpr char kNoAiSitesUrl[] = "chrome://magican-settings/no_ai_sites.html";
constexpr char kNoAiSitesMessage[] = "magicanNoAiSites";

#if defined(MAGICAN_WITH_THIS_MAC_SETTINGS)
base::span<const uint8_t> ThisMacResource(std::string_view path) {
  if (path.empty() || path.starts_with('#')) {
    return kThisMacHtml;
  }
  if (path == "this-mac.js") {
    return kThisMacJs;
  }
  if (path == "this-mac.css") {
    return kThisMacCss;
  }
  return {};
}
#endif

class SettingsMessageHandler final : public content::WebUIMessageHandler {
 public:
  void RegisterMessages() override {
    web_ui()->RegisterMessageCallback(
        kNoAiSitesMessage,
        base::BindRepeating(&SettingsMessageHandler::ManageNoAiSites,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        kSettingsInvokeMessage,
        base::BindRepeating(&SettingsMessageHandler::Invoke,
                            base::Unretained(this)));
  }

  void OnJavascriptDisallowed() override {
    appearance_observation_.reset();
    weak_factory_.InvalidateWeakPtrs();
  }

 private:
  void ManageNoAiSites(const base::ListValue& values) {
    auto* frame = web_ui()->GetRenderFrameHost();
    if (!frame || !IsActiveRegularPrimaryFrame(*frame) ||
        frame->GetLastCommittedURL() != GURL(kNoAiSitesUrl) ||
        frame->GetWebUI() != web_ui() || values.empty() ||
        !values[0].is_string() || values[0].GetString().size() > 128) {
      return;
    }
    AllowJavascript();
    auto* profile = Profile::FromBrowserContext(frame->GetBrowserContext());
    if (values.size() != 1) {
      if (values.size() != 3 || !values[1].is_string() ||
          values[1].GetString().empty() ||
          values[1].GetString().size() > 1024 || !values[2].is_bool()) {
        ResolveJavascriptCallback(
            values[0], SettingsUiError("Enter a website or IP address."));
        return;
      }
      const std::string& site = values[1].GetString();
      const GURL url(site.find("://") == std::string::npos ? "https://" + site
                                                           : site);
      if (!SetNoAiSiteRule(*profile, url, values[2].GetBool())) {
        ResolveJavascriptCallback(
            values[0], SettingsUiError("Enter a website or IP address."));
        return;
      }
    }
    ResolveJavascriptCallback(
        values[0], base::DictValue()
                       .Set("ok", true)
                       .Set("sites", profile->GetPrefs()
                                         ->GetList(prefs::kMagicanNoAiSites)
                                         .Clone()));
  }

  content::RenderFrameHost* AdmittedFrame() {
    auto* frame = web_ui()->GetRenderFrameHost();
    if (!frame || !IsActiveRegularPrimaryFrame(*frame) ||
        !IsLocalSettingsUrl(frame->GetLastCommittedURL()) ||
        frame->GetWebUI() != web_ui()) {
      return nullptr;
    }
    return frame;
  }

  void Invoke(const base::ListValue& values) {
    auto* frame = AdmittedFrame();
    if (!frame || values.empty() || !values[0].is_string() ||
        values[0].GetString().size() > 128) {
      return;
    }
    AllowJavascript();
    auto callback_id = values[0].Clone();
    if (values.size() != 3 || !values[1].is_string() ||
        values[1].GetString().size() > 64 || !values[2].is_dict()) {
      const auto result = SettingsUiError("Invalid Magican Settings arguments");
      ResolveJavascriptCallback(callback_id, result);
      return;
    }
    const std::string& command = values[1].GetString();
    if (command == "appearanceGet" || command == "appearanceSet") {
      HandleAppearance(*frame, callback_id, command, values[2].GetDict());
      return;
    }
    // Magican sync stays off the security-sensitive command map. The frame
    // is already admitted, and only this page can reach the handler.
    if (command.starts_with("sync")) {
      HandleSyncSettingsCommand(
          *frame, command, values[2].GetDict().Clone(),
          base::BindOnce(&SettingsMessageHandler::Reply,
                         weak_factory_.GetWeakPtr(), std::move(callback_id)));
      return;
    }
    RunSettingsUiCommand(
        *frame, command, values[2].GetDict().Clone(),
        base::BindOnce(&SettingsMessageHandler::Reply,
                       weak_factory_.GetWeakPtr(), std::move(callback_id)));
  }

  void HandleAppearance(content::RenderFrameHost& frame,
                        const base::Value& callback_id,
                        std::string_view command,
                        const base::DictValue& args) {
    if (frame.GetLastCommittedURL().path() != "/") {
      ResolveJavascriptCallback(
          callback_id, SettingsUiError("Open This Mac to change appearance."));
      return;
    }
    auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
    if (command == "appearanceGet") {
      if (!args.empty()) {
        ResolveJavascriptCallback(
            callback_id, SettingsUiError("Invalid appearance request."));
        return;
      }
      if (!appearance_observation_) {
        appearance_observation_ =
            std::make_unique<theme::ProfileAppearanceObservation>(
                *profile,
                base::BindRepeating(&SettingsMessageHandler::NotifyAppearance,
                                    base::Unretained(this)));
      }
    } else {
      const auto* variant = args.FindString("theme");
      const auto* auto_family = args.FindString("autoFamily");
      if (args.size() != 2 || !variant || !auto_family ||
          !frame.ConsumeTransientUserActivation() ||
          !theme::SaveAppearance(*profile, *variant, *auto_family)) {
        ResolveJavascriptCallback(
            callback_id, SettingsUiError("Could not save appearance."));
        return;
      }
    }
    ResolveJavascriptCallback(
        callback_id,
        base::DictValue()
            .Set("ok", true)
            .Set("value", theme::ProfileAppearanceValue(*profile)));
  }

  void NotifyAppearance() {
    auto* frame = IsJavascriptAllowed() ? AdmittedFrame() : nullptr;
    if (frame && frame->GetLastCommittedURL().path() == "/") {
      FireWebUIListener(
          "magican-settings-appearance",
          theme::ProfileAppearanceValue(
              *Profile::FromBrowserContext(frame->GetBrowserContext())));
    }
  }

  void Reply(base::Value callback_id, base::DictValue result) {
    if (IsJavascriptAllowed() && AdmittedFrame()) {
      ResolveJavascriptCallback(callback_id, result);
    }
  }

  std::unique_ptr<theme::ProfileAppearanceObservation> appearance_observation_;
  base::WeakPtrFactory<SettingsMessageHandler> weak_factory_{this};
};

}  // namespace

SettingsUI::SettingsUI(content::WebUI* web_ui) : WebUIController(web_ui) {
  auto* source = content::WebUIDataSource::CreateAndAdd(
      web_ui->GetWebContents()->GetBrowserContext(), kSettingsHost);
  source->AddResourcePath("host_bridge.js",
                          IDR_MAGICAN_SETTINGS_HOST_BRIDGE_JS);
  source->AddResourcePath("settings.js", IDR_MAGICAN_SETTINGS_JS);
  source->AddResourcePath("no_ai_sites.html", IDR_MAGICAN_NO_AI_SITES_HTML);
  source->AddResourcePath("no_ai_sites.js", IDR_MAGICAN_NO_AI_SITES_JS);
  // The styled This Mac bundle replaces only the empty path. /sync stays the
  // sync page either way.
  source->AddResourcePath("sync", IDR_MAGICAN_SETTINGS_HTML);
  source->SetDefaultResource(IDR_MAGICAN_SETTINGS_HTML);
#if defined(MAGICAN_WITH_THIS_MAC_SETTINGS)
  source->SetRequestFilter(
      base::BindRepeating([](const std::string& path) {
        return !ThisMacResource(path).empty();
      }),
      base::BindRepeating([](const std::string& path,
                             content::WebUIDataSource::GotDataCallback reply) {
        std::move(reply).Run(base::MakeRefCounted<base::RefCountedStaticMemory>(
            ThisMacResource(path)));
      }));
#endif
  // The bundled This Mac Svelte templates use innerHTML, as Setup does.
  // Only the registered bundled scripts and Chromium modules can execute.
  source->DisableTrustedTypesCSP();
  using Directive = network::mojom::CSPDirectiveName;
  source->OverrideContentSecurityPolicy(
      Directive::ScriptSrc, "script-src 'self' chrome://resources;");
  source->OverrideContentSecurityPolicy(Directive::StyleSrc,
                                        "style-src 'self' 'unsafe-inline';");
  source->OverrideContentSecurityPolicy(Directive::FontSrc,
                                        "font-src 'self' data:;");
  source->OverrideContentSecurityPolicy(Directive::ImgSrc,
                                        "img-src 'self' data:;");
  source->OverrideContentSecurityPolicy(Directive::ConnectSrc,
                                        "connect-src 'none';");
  source->OverrideContentSecurityPolicy(Directive::FrameSrc,
                                        "frame-src 'none';");
  web_ui->AddMessageHandler(std::make_unique<SettingsMessageHandler>());
  // This Mac's runtime controls (parity lane D, D2): the lifecycle seam
  // with this page's own list (kThisMacCommands), on its own message since
  // magicanInvoke is the settings dispatcher's. Only the This Mac document
  // is answered; `/sync` shares this host and origin. No hand-off: this
  // page has no finish_setup.
  web_ui->AddMessageHandler(std::make_unique<runtime::LifecycleMessageHandler>(
      GURL(kSettingsUrl), runtime::kThisMacCommands, runtime::kNoPlacements,
      nullptr, {.message = runtime::kThisMacInvokeMessage, .path = "/"}));
}

SettingsUI::~SettingsUI() = default;

SettingsUIConfig::SettingsUIConfig()
    : DefaultWebUIConfig(content::kChromeUIScheme, kSettingsHost) {}

bool SettingsUIConfig::IsWebUIEnabled(
    content::BrowserContext* browser_context) {
  auto* profile = Profile::FromBrowserContext(browser_context);
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord();
}

}  // namespace magican::settings_ui
