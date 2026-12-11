// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/browser_ui/magican_about_versions.h"

#include <optional>
#include <utility>

#include "base/json/json_reader.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "chrome/browser/magican/browser_ui/browser_ui.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/storage_partition.h"
#include "net/base/load_flags.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/fetch_api.mojom.h"
#include "url/gurl.h"

namespace magican::browser_ui {
namespace {

constexpr size_t kMaxHealthBodyBytes = 256 * 1024;
constexpr auto kHealthTimeout = base::Seconds(5);

constexpr net::NetworkTrafficAnnotationTag kAboutHealthTraffic =
    net::DefineNetworkTrafficAnnotation("magican_about_versions", R"(
      semantics {
        sender: "Magican About Page"
        description:
          "Reads the local Magican engine version and build for the browser "
          "About page."
        trigger: "Opening chrome://settings/help."
        data: "None."
        destination: LOCAL
        internal {
          contacts {
            owners: "//chrome/browser/magican/browser_ui/BUILD.gn"
          }
        }
        user_data {
          type: NONE
        }
        last_reviewed: "2026-12-11"
      }
      policy {
        cookies_allowed: NO
        setting: "Cannot be disabled. The request stays on the local engine."
        policy_exception_justification: "Not implemented."
      })");

std::string TokenFromDict(const base::DictValue& dict, std::string_view key) {
  const std::string* value = dict.FindString(key);
  return value ? NormalizeVersionToken(*value) : std::string();
}

void OnHealthComplete(base::OnceCallback<void(base::DictValue)> callback,
                      std::optional<std::string> body) {
  std::move(callback).Run(CurrentMagicanAboutVersionDict(
      body.has_value() ? *body : std::string_view()));
}

}  // namespace

std::string NormalizeVersionToken(std::string_view raw) {
  const std::string value(
      base::TrimWhitespaceASCII(raw, base::TRIM_ALL));
  if (value.empty() || value.size() > 128) {
    return {};
  }
  for (const char c : value) {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                    (c >= 'a' && c <= 'z') || c == '.' || c == '_' ||
                    c == '+' || c == '-';
    if (!ok) {
      return {};
    }
  }
  return value;
}

MagicanAboutVersions VersionsFromHealthBody(std::string_view body) {
  MagicanAboutVersions versions;
  const std::optional<base::DictValue> json =
      base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  if (!json) {
    return versions;
  }
  if (const base::DictValue* named = json->FindDict("versions")) {
    versions.engine = TokenFromDict(*named, "magician");
  }
  if (versions.engine.empty()) {
    versions.engine = TokenFromDict(*json, "version");
  }
  if (const base::DictValue* headroom = json->FindDict("stack_headroom")) {
    if (const base::DictValue* identity = headroom->FindDict("build_identity")) {
      versions.build = TokenFromDict(*identity, "value");
    }
  }
  return versions;
}

base::DictValue MagicanAboutVersionDict(const MagicanAboutVersions& versions) {
  base::DictValue dict;
  dict.Set("ui", versions.ui);
  dict.Set("engine", versions.engine);
  dict.Set("build", versions.build);
  return dict;
}

base::DictValue CurrentMagicanAboutVersionDict(std::string_view body) {
  MagicanAboutVersions versions = VersionsFromHealthBody(body);
  versions.ui = NormalizeVersionToken(ReadPackagedUiVersion());
  return MagicanAboutVersionDict(versions);
}

std::unique_ptr<network::SimpleURLLoader> FetchMagicanAboutVersions(
    Profile* profile,
    base::OnceCallback<void(base::DictValue)> callback) {
  if (!profile || !callback) {
    return nullptr;
  }
  auto factory = profile->GetDefaultStoragePartition()
                     ->GetURLLoaderFactoryForBrowserProcess();
  if (!factory) {
    return nullptr;
  }
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = GURL(chrome::kMagicianEngineOrigin).Resolve("/health");
  request->method = "GET";
  request->load_flags = net::LOAD_BYPASS_PROXY | net::LOAD_DISABLE_CACHE;
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->redirect_mode = network::mojom::RedirectMode::kError;

  auto loader =
      network::SimpleURLLoader::Create(std::move(request), kAboutHealthTraffic);
  loader->SetTimeoutDuration(kHealthTimeout);
  loader->DownloadToString(factory.get(),
                           base::BindOnce(&OnHealthComplete, std::move(callback)),
                           kMaxHealthBodyBytes);
  return loader;
}

}  // namespace magican::browser_ui
