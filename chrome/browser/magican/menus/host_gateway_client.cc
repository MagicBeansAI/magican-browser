// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/host_gateway_client.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/memory/scoped_refptr.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/host/token_files.h"
#endif
#include "chrome/browser/magican/menus/menus_bridge.h"
#include "net/base/load_flags.h"
#include "net/base/net_errors.h"
#include "net/http/http_response_headers.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/fetch_api.mojom-shared.h"
#include "url/gurl.h"

namespace magican::menus {

namespace {

// The extension's Magician timeout (E/config.js:13).
constexpr base::TimeDelta kRequestTimeout = base::Seconds(20);
constexpr size_t kMaxHostTokenLength = 256;

constexpr net::NetworkTrafficAnnotationTag kTrafficAnnotation =
    net::DefineNetworkTrafficAnnotation("magican_contextual_assist_open", R"(
        semantics {
          sender: "Magican context menu"
          description:
            "Asks the local Magican host to open contextual Assist for the "
            "page or selected text."
          trigger:
            "The user picks 'Magican' or 'Ask Magican about this page' in "
            "the page context menu."
          data:
            "On macOS, a one-time browser probe token. The browser retains "
            "the page and selection context for its signed helper. Other "
            "callers pass the URL, title, tab and window details, and any "
            "selected or editable text from a non-secure field."
          destination: LOCAL
          internal {
            contacts {
              owners: "//chrome/browser/magican/menus/BUILD.gn"
            }
          }
          user_data {
            type: USER_CONTENT
            type: WEB_CONTENT
          }
          last_reviewed: "2026-12-01"
        }
        policy {
          cookies_allowed: NO
          setting:
            "Only sent while native automation is on (the default; "
            "--disable-features=MagicanNativeAutomation turns it off) and "
            "the user picks the item."
          policy_exception_justification:
            "A loopback call to the user's own Magican host."
        })");

constexpr net::NetworkTrafficAnnotationTag kDrawTrafficAnnotation =
    net::DefineNetworkTrafficAnnotation("magican_draw_overlay_open", R"(
        semantics {
          sender: "Magican context menu"
          description:
            "Asks the local Magican host to open the Draw overlay, the "
            "on-screen markup surface."
          trigger:
            "The user picks 'Draw' in the Magican page context menu."
          data:
            "Only the per-launch host token and a fixed working status. No "
            "page, selection or tab content leaves the browser on this call."
          destination: LOCAL
          internal {
            contacts {
              owners: "//chrome/browser/magican/menus/BUILD.gn"
            }
          }
          last_reviewed: "2026-12-14"
        }
        policy {
          cookies_allowed: NO
          setting:
            "Only sent while native automation is on (the default; "
            "--disable-features=MagicanNativeAutomation turns it off) and "
            "the user picks the item."
          policy_exception_justification:
            "A loopback call to the user's own Magican host."
        })");

#if !BUILDFLAG(IS_MAC) && !BUILDFLAG(IS_LINUX)
// Mac and Linux read the token through the host gateway. This cap is only
// compiled with the direct file read.
constexpr size_t kMaxHostTokenFileBytes = 512;

std::optional<std::string> ReadHostToken(const base::FilePath& path) {
  std::string contents;
  if (!base::ReadFileToStringWithMaxSize(path, &contents,
                                         kMaxHostTokenFileBytes)) {
    return std::nullopt;
  }
  return ParseHostToken(contents);
}
#endif

void OnOpenAnswered(std::unique_ptr<network::SimpleURLLoader> loader,
                    scoped_refptr<net::HttpResponseHeaders> headers) {
  const int status = headers ? headers->response_code() : 0;
  if (loader->NetError() != net::OK || status < 200 || status > 299) {
    LOG(WARNING) << "magican menus: the host gateway rejected the menus' "
                    "open (net error "
                 << loader->NetError() << ", HTTP " << status << ")";
  }
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
std::optional<std::string> ReadGatewayToken() {
  return host::ReadGatewayToken(host::ResolveGatewayRuntimeRoot());
}
#endif

void SendOpen(GURL url,
              base::DictValue payload,
              bool draw_overlay,
              std::optional<std::string> token) {
  if (!token) {
    LOG(WARNING) << "magican menus: no host gateway token in the run "
                    "directory";
    return;
  }
  if (!g_browser_process) {
    return;
  }
  std::optional<std::string> body = base::WriteJsonWithOptions(
      payload, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
  if (!body) {
    return;
  }
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = std::move(url);
  request->method = "POST";
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  // The token must not follow a redirect anywhere else.
  request->redirect_mode = network::mojom::RedirectMode::kError;
  // Nor go through a proxy: a manual proxy configuration can remove the
  // implicit loopback bypass (net/docs/proxy.md, "Overriding the implicit
  // bypass rules"), which would hand the token and the selected text to the
  // proxy. LOAD_BYPASS_PROXY forces a direct connection
  // (http_stream_factory_job_controller.cc:843).
  request->load_flags = net::LOAD_BYPASS_PROXY;
  request->headers.SetHeader(kHostTokenHeader, *token);
  std::unique_ptr<network::SimpleURLLoader> loader =
      network::SimpleURLLoader::Create(
          std::move(request),
          draw_overlay ? kDrawTrafficAnnotation : kTrafficAnnotation);
  loader->AttachStringForUpload(std::move(*body), "application/json");
  loader->SetTimeoutDuration(kRequestTimeout);
  loader->SetAllowHttpErrorResults(true);
  network::SimpleURLLoader* const raw_loader = loader.get();
  raw_loader->DownloadHeadersOnly(
      g_browser_process->shared_url_loader_factory().get(),
      base::BindOnce(&OnOpenAnswered, std::move(loader)));
}

}  // namespace

std::optional<std::string> ParseHostToken(std::string_view file_contents) {
  const std::string_view token =
      base::TrimWhitespaceASCII(file_contents, base::TRIM_ALL);
  if (token.empty() || token.size() > kMaxHostTokenLength) {
    return std::nullopt;
  }
  for (const char c : token) {
    if (!base::IsAsciiAlphaNumeric(c) && c != '-' && c != '_') {
      return std::nullopt;
    }
  }
  return std::string(token);
}

bool HostGatewayTokenParses() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  std::optional<std::string> token = ReadGatewayToken();
  const bool parses = token.has_value();
  if (token) {
    std::ranges::fill(*token, '\0');
  }
  return parses;
#else
  return false;
#endif
}

void PostContextualAssistOpen(base::DictValue payload) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  // Read the checked gateway token independently of automation overrides.
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
       base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&ReadGatewayToken),
      base::BindOnce(&SendOpen, GURL(kContextualAssistOpenUrl),
                     std::move(payload), /*draw_overlay=*/false));
#else
  const base::FilePath run_directory = GetRunDirectory();
  if (run_directory.empty()) {
    LOG(WARNING) << "magican menus: the browser.sock run directory is not "
                    "known yet, so the host gateway token cannot be read";
    return;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
       base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&ReadHostToken,
                     run_directory.AppendASCII(kHostTokenFileName)),
      base::BindOnce(&SendOpen, GURL(kContextualAssistOpenUrl),
                     std::move(payload), /*draw_overlay=*/false));
#endif
}

void PostDrawOverlayOpen() {
#if BUILDFLAG(IS_MAC)
  // The same token read as the Assist open; the surface is the signed
  // helper's panel, so the row is macOS-only and this stays too.
  base::DictValue body;
  body.Set("status", "working");
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
       base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&ReadGatewayToken),
      base::BindOnce(&SendOpen, GURL(kDrawOverlayStatusUrl), std::move(body),
                     /*draw_overlay=*/true));
#endif
}

}  // namespace magican::menus
