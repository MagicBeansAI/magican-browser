// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/import/import_ui.h"

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/ref_counted_memory.h"
#include "chrome/browser/magican/import/import_constants.h"
#include "chrome/browser/magican/import/import_page_handler.h"
#include "chrome/browser/magican/import/import_resources.h"
#include "chrome/browser/profiles/profile.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_data_source.h"
#include "content/public/common/url_constants.h"
#include "services/network/public/mojom/content_security_policy.mojom.h"

namespace magican::browser_import {

namespace {

Profile* LocalProfile(content::BrowserContext* context) {
  auto* profile = context ? Profile::FromBrowserContext(context) : nullptr;
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord()
             ? profile
             : nullptr;
}

std::string_view Resource(std::string_view path) {
  if (path.empty()) {
    return kImportHtml;
  }
  if (path == "import.js") {
    return kImportJs;
  }
  if (path == "import.css") {
    return kImportCss;
  }
  return {};
}

}  // namespace

ImportUI::ImportUI(content::WebUI* web_ui) : content::WebUIController(web_ui) {
  Profile* profile =
      LocalProfile(web_ui->GetWebContents()->GetBrowserContext());
  if (!profile) {
    return;
  }
  // The same CSP as the setup pages (AddSetupSource): scripts only from the
  // three built-in resources, no network and no frames. Every read goes
  // through the handler.
  auto* source = content::WebUIDataSource::CreateAndAdd(profile, kImportHost);
  source->SetRequestFilter(
      base::BindRepeating(
          [](const std::string& path) { return !Resource(path).empty(); }),
      base::BindRepeating([](const std::string& path,
                             content::WebUIDataSource::GotDataCallback reply) {
        std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
            std::string(Resource(path))));
      }));
  // Svelte instantiates its compiled templates through innerHTML.
  source->DisableTrustedTypesCSP();
  using Directive = network::mojom::CSPDirectiveName;
  source->OverrideContentSecurityPolicy(Directive::ScriptSrc,
                                        "script-src 'self';");
  source->OverrideContentSecurityPolicy(Directive::ConnectSrc,
                                        "connect-src 'none';");
  source->OverrideContentSecurityPolicy(Directive::FrameSrc,
                                        "frame-src 'none';");

  if (kImportJs.empty()) {
    return;
  }
  web_ui->AddMessageHandler(std::make_unique<ImportPageHandler>(profile));
}

ImportUI::~ImportUI() = default;

ImportUIConfig::ImportUIConfig()
    : content::DefaultWebUIConfig<ImportUI>(content::kChromeUIScheme,
                                            kImportHost) {}

bool ImportUIConfig::IsWebUIEnabled(content::BrowserContext* context) {
  return LocalProfile(context) != nullptr;
}

}  // namespace magican::browser_import
