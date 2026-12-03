// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/offline/offline_ui.h"

#include <algorithm>
#include <array>
#include <utility>

#include "base/command_line.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/synchronization/lock.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_data_source.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "content/public/common/url_constants.h"
#include "net/base/load_flags.h"
#include "net/base/net_errors.h"
#include "net/base/url_util.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/content_security_policy.mojom.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "url/origin.h"

namespace magican::offline {
namespace {

constexpr char kDefaultUiOrigin[] = "http://127.0.0.1:3002";
constexpr char kDefaultTargetPath[] = "/feed";
constexpr auto kHealthProbeTimeout = base::Seconds(2);
constexpr size_t kMaxHealthBodyBytes = 8192;

constexpr net::NetworkTrafficAnnotationTag kHealthTraffic =
    net::DefineNetworkTrafficAnnotation("magican_offline_health", R"(
      semantics {
        sender: "Magican Offline Page"
        description:
          "Checks whether the local Magician UI server has finished starting "
          "when an offline Magican page is displayed."
        trigger:
          "Opening or retrying chrome://magican-offline/ or clicking Start "
          "Magician."
        data: "None."
        destination: LOCAL
        internal {
          contacts {
            owners: "//chrome/browser/magican/offline/BUILD.gn"
          }
        }
        user_data {
          type: NONE
        }
        last_reviewed: "2026-12-02"
      }
      policy {
        cookies_allowed: NO
        setting:
          "Only sent from chrome://magican-offline/ when MagicanPhase3 is "
          "enabled."
        policy_exception_justification:
          "Local loopback health check for the user's own Magician server."
      })");

constexpr std::string_view kHtml = R"HTML(
<!doctype html>
<html lang="en">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Magican · Offline</title>
<link rel="stylesheet" href="offline.css">
<script src="offline.js" defer></script>
<main class="shell">
  <section class="card" aria-live="polite">
    <p class="eyebrow">Magican offline</p>
    <h1>Magican isn&rsquo;t running</h1>
    <p class="copy">
      Normal web browsing still works. Start Magican to reconnect your Feed,
      Loom, and Thread.
    </p>
    <p id="target" class="target" hidden></p>
    <p id="status" class="status" role="status">Waiting to check connection…</p>
    <div class="actions">
      <button id="start" class="btn-primary" type="button">Start Magican</button>
      <button id="retry" class="btn-outline" type="button">Retry</button>
      <button id="settings" class="btn-outline" type="button">Settings…</button>
    </div>
  </section>
</main>
)HTML";

constexpr std::string_view kCss = R"CSS(
:root {
  color-scheme: light dark;
  --font-primary: 'Nunito', 'Quicksand', -apple-system, BlinkMacSystemFont, sans-serif;
  --font-display: 'Fredoka', 'Outfit', 'Nunito', -apple-system, sans-serif;
  --font-mono: 'Geist Mono', 'JetBrains Mono', ui-monospace, 'SF Mono', Menlo, monospace;
  --bg-base: light-dark(#fff9f4, #1d1622);
  --bg-card: light-dark(#ffffff, #2c2233);
  --bg-soft: light-dark(#fbeee6, #2f2436);
  --border-soft: light-dark(#f1e4dc, #3a2d40);
  --border-default: light-dark(#e6d6cc, #4d3c54);
  --text-primary: light-dark(#2b2230, #f6ecf4);
  --text-secondary: light-dark(#5a4e60, #d6c6d6);
  --text-on-accent: #ffffff;
  --accent-primary: light-dark(#e8505f, #ff8a94);
  --accent-fill: light-dark(#e8505f, #ed0014);
  --accent-fill-hover: light-dark(#d63e4e, #ff9fa8);
  --shadow-sm: 0 1px 2px light-dark(rgb(120 60 60 / 0.06), rgb(8 4 12 / 0.4));
}
* { box-sizing: border-box; }
body {
  margin: 0;
  background: var(--bg-base);
  color: var(--text-primary);
  font-family: var(--font-primary);
  font-size: 0.95rem;
  line-height: 1.5;
  -webkit-font-smoothing: antialiased;
}
.shell {
  min-height: 100vh;
  display: flex;
  align-items: center;
  justify-content: center;
  padding: 1.25rem;
}
.card {
  width: 100%;
  max-width: 28rem;
  background: var(--bg-card);
  border: 1px solid var(--border-soft);
  border-radius: 14px;
  padding: 1.35rem 1.4rem;
  box-shadow: var(--shadow-sm);
  display: flex;
  flex-direction: column;
  gap: 0.7rem;
}
.eyebrow {
  margin: 0;
  font-family: var(--font-mono);
  font-size: 0.72rem;
  letter-spacing: 0.06em;
  text-transform: uppercase;
  color: var(--text-secondary);
}
h1 {
  margin: 0;
  font-family: var(--font-display);
  font-size: clamp(1.25rem, 2.5vw, 1.55rem);
  font-weight: 680;
  line-height: 1.2;
}
.copy, .status {
  margin: 0;
  color: var(--text-secondary);
  font-size: 0.88rem;
}
.target {
  margin: 0;
  padding: 0.35rem 0.55rem;
  border-radius: 7px;
  border: 1px solid var(--border-soft);
  background: var(--bg-soft);
  font-family: var(--font-mono);
  font-size: 0.76rem;
  color: var(--text-primary);
  overflow-wrap: anywhere;
}
.status {
  padding: 0.48rem 0.68rem;
  border-radius: 8px;
  border: 1px solid var(--border-soft);
  background: var(--bg-soft);
  color: var(--text-primary);
}
.actions {
  display: flex;
  flex-wrap: wrap;
  gap: 0.5rem;
  margin-top: 0.25rem;
}
button {
  font: inherit;
  min-height: 34px;
  border-radius: 8px;
  padding: 0.45rem 0.9rem;
  font-size: 0.84rem;
  font-weight: 650;
  cursor: pointer;
}
.btn-primary {
  background: var(--accent-fill);
  color: var(--text-on-accent);
  border: 1px solid var(--accent-fill);
}
.btn-primary:hover:not(:disabled) {
  background: var(--accent-fill-hover);
  border-color: var(--accent-fill-hover);
}
.btn-outline {
  background: var(--bg-card);
  color: var(--text-primary);
  border: 1px solid var(--border-default);
}
.btn-outline:hover:not(:disabled) {
  background: var(--bg-soft);
}
button:disabled {
  opacity: 0.6;
  cursor: default;
}
button:focus-visible {
  outline: 2px solid var(--accent-primary);
  outline-offset: 2px;
}
)CSS";

constexpr std::string_view kJs = R"JS(
'use strict';
const byId = (id) => document.getElementById(id);
const params = new URLSearchParams(window.location.search);
const target = params.get('target') || '';
if (target) {
  byId('target').textContent = target;
  byId('target').hidden = false;
}
window.offlineStatus = (state) => {
  byId('status').textContent = state.message ||
      (state.ready ? 'Magican is running. Reconnecting…' :
       state.starting ? 'Starting Magican…' : 'Magican is stopped.');
  byId('start').disabled = Boolean(state.starting || !state.canStart);
  byId('retry').disabled = Boolean(state.starting);
};
byId('start').addEventListener('click', () => chrome.send('start', [target]));
byId('retry').addEventListener('click', () => chrome.send('retry', [target]));
byId('settings').addEventListener('click', () => chrome.send('open_settings'));
chrome.send('status', [target]);
)JS";

std::string_view Resource(std::string_view path) {
  if (path.empty()) {
    return kHtml;
  }
  if (path == "offline.js") {
    return kJs;
  }
  if (path == "offline.css") {
    return kCss;
  }
  return {};
}

base::Lock& HandlerLock() {
  static base::NoDestructor<base::Lock> lock;
  return *lock;
}

StartMagicianCallback& HandlerStorage() {
  static base::NoDestructor<StartMagicianCallback> handler;
  return *handler;
}

StartMagicianCallback GetStartMagicianHandler() {
  base::AutoLock scoped(HandlerLock());
  return HandlerStorage();
}

GURL GetUiOrigin() {
  const GURL origin(
      base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII(
          switches::kMagicanUiOrigin));
  return chrome::IsValidMagicanUiOrigin(origin) ? origin
                                                : GURL(kDefaultUiOrigin);
}

Profile* LocalProfile(content::BrowserContext* context) {
  auto* profile = Profile::FromBrowserContext(context);
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord()
             ? profile
             : nullptr;
}

void LoadOfflinePageDeferred(base::WeakPtr<content::WebContents> web_contents,
                             const GURL& offline_url) {
  if (!web_contents) {
    return;
  }
  content::NavigationController::LoadURLParams params(offline_url);
  params.referrer = content::Referrer();
  params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  params.should_replace_current_entry = true;
  params.force_no_https_upgrade = true;
  web_contents->GetController().LoadURLWithParams(params);
}

class OfflineNavigationThrottle final : public content::NavigationThrottle {
 public:
  explicit OfflineNavigationThrottle(
      content::NavigationThrottleRegistry& registry)
      : content::NavigationThrottle(registry) {}

  OfflineNavigationThrottle(const OfflineNavigationThrottle&) = delete;
  OfflineNavigationThrottle& operator=(const OfflineNavigationThrottle&) =
      delete;
  ~OfflineNavigationThrottle() override = default;

  ThrottleCheckResult WillFailRequest() override {
    content::NavigationHandle* handle = navigation_handle();
    if (!handle || !handle->IsInPrimaryMainFrame() || handle->IsErrorPage()) {
      return PROCEED;
    }
    if (!ShouldInterceptFailedNavigation(GetUiOrigin(), handle->GetURL(),
                                         handle->GetNetErrorCode())) {
      return PROCEED;
    }
    content::WebContents* contents = handle->GetWebContents();
    if (!contents) {
      return PROCEED;
    }
    const GURL offline_url =
        BuildOfflinePageUrl(handle->GetURL().PathForRequest());
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(&LoadOfflinePageDeferred, contents->GetWeakPtr(),
                       offline_url));
    return CANCEL_AND_IGNORE;
  }

  const char* GetNameForLogging() override {
    return "MagicanOfflineNavigationThrottle";
  }
};

class OfflineMessageHandler final : public content::WebUIMessageHandler {
 public:
  void RegisterMessages() override {
    web_ui()->RegisterMessageCallback(
        "status", base::BindRepeating(&OfflineMessageHandler::HandleStatus,
                                      base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "start", base::BindRepeating(&OfflineMessageHandler::HandleStart,
                                     base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "retry", base::BindRepeating(&OfflineMessageHandler::HandleRetry,
                                     base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "open_settings",
        base::BindRepeating(&OfflineMessageHandler::HandleOpenSettings,
                            base::Unretained(this)));
  }

  void OnJavascriptDisallowed() override {
    weak_factory_.InvalidateWeakPtrs();
    health_loader_.reset();
    starting_ = false;
  }

 private:
  content::RenderFrameHost* AdmittedFrame() {
    content::RenderFrameHost* frame = web_ui()->GetRenderFrameHost();
    if (!frame || !IsOfflineUiUrl(frame->GetLastCommittedURL()) ||
        frame->GetWebUI() != web_ui()) {
      return nullptr;
    }
    return frame;
  }

  std::string CurrentTargetFromUrl() {
    content::WebContents* contents = web_ui()->GetWebContents();
    if (!contents) {
      return kDefaultTargetPath;
    }
    std::string raw_target;
    if (net::GetValueForKeyInQuery(contents->GetLastCommittedURL(), "target",
                                   &raw_target)) {
      return SanitizeOfflineTargetPath(raw_target).value_or(kDefaultTargetPath);
    }
    return kDefaultTargetPath;
  }

  void HandleStatus(const base::ListValue& args) {
    if (!AdmittedFrame()) {
      return;
    }
    AllowJavascript();
    std::string target = (!args.empty() && args[0].is_string())
                             ? args[0].GetString()
                             : CurrentTargetFromUrl();
    ProbeHealth(/*navigate_if_ready=*/false, std::move(target),
                "Magican is not responding on the local port.");
  }

  void HandleStart(const base::ListValue& args) {
    auto* frame = AdmittedFrame();
    if (!frame || !frame->ConsumeTransientUserActivation()) {
      return;
    }
    AllowJavascript();
    if (starting_) {
      return;
    }
    std::string target = (!args.empty() && args[0].is_string())
                             ? args[0].GetString()
                             : CurrentTargetFromUrl();
    StartMagicianCallback handler = GetStartMagicianHandler();
    if (!handler) {
      constexpr char kNoHandlerMessage[] =
          "Start Magican runtime service from Settings or menu bar, "
          "then click Retry.";
      PushStatus(/*ready=*/false, /*starting=*/false, /*can_start=*/true,
                 kNoHandlerMessage);
      ProbeHealth(/*navigate_if_ready=*/true, std::move(target),
                  kNoHandlerMessage);
      return;
    }
    starting_ = true;
    PushStatus(/*ready=*/false, /*starting=*/true, /*can_start=*/true,
               "Starting Magican…");
    handler.Run(base::BindOnce(&OfflineMessageHandler::OnStartComplete,
                               weak_factory_.GetWeakPtr(), std::move(target)));
  }

  void HandleRetry(const base::ListValue& args) {
    auto* frame = AdmittedFrame();
    if (!frame || !frame->ConsumeTransientUserActivation()) {
      return;
    }
    AllowJavascript();
    std::string target = (!args.empty() && args[0].is_string())
                             ? args[0].GetString()
                             : CurrentTargetFromUrl();
    NavigateToTarget(target);
  }

  void HandleOpenSettings(const base::ListValue& args) {
    auto* frame = AdmittedFrame();
    content::WebContents* contents = web_ui()->GetWebContents();
    Profile* profile =
        contents ? LocalProfile(contents->GetBrowserContext()) : nullptr;
    if (!profile || !frame || !frame->ConsumeTransientUserActivation()) {
      return;
    }
    AllowJavascript();
    NavigateParams params(profile, GURL("chrome://magican-settings/"),
                          ui::PAGE_TRANSITION_LINK);
    params.disposition = WindowOpenDisposition::kNewForegroundTab;
    params.window_action = NavigateParams::WindowAction::kShowWindow;
    ::Navigate(&params);
  }

  void ProbeHealth(bool navigate_if_ready,
                   std::string target,
                   std::string offline_message) {
    content::WebContents* contents = web_ui()->GetWebContents();
    Profile* profile =
        contents ? LocalProfile(contents->GetBrowserContext()) : nullptr;
    if (!profile) {
      return;
    }
    auto factory = profile->GetDefaultStoragePartition()
                       ->GetURLLoaderFactoryForBrowserProcess();
    if (!factory) {
      return;
    }
    auto request = std::make_unique<network::ResourceRequest>();
    request->url = GetUiOrigin().Resolve("/health");
    request->method = "GET";
    request->load_flags = net::LOAD_BYPASS_PROXY | net::LOAD_DISABLE_CACHE;
    request->credentials_mode = network::mojom::CredentialsMode::kOmit;

    health_loader_ =
        network::SimpleURLLoader::Create(std::move(request), kHealthTraffic);
    health_loader_->SetTimeoutDuration(kHealthProbeTimeout);
    health_loader_->DownloadToString(
        factory.get(),
        base::BindOnce(&OfflineMessageHandler::OnHealthProbeComplete,
                       weak_factory_.GetWeakPtr(), navigate_if_ready,
                       std::move(target), std::move(offline_message)),
        kMaxHealthBodyBytes);
  }

  void OnHealthProbeComplete(bool navigate_if_ready,
                             std::string target,
                             std::string offline_message,
                             std::optional<std::string> body) {
    health_loader_.reset();
    const bool ready = body.has_value() && !body->empty();
    if (ready) {
      starting_ = false;
      PushStatus(/*ready=*/true, /*starting=*/false, /*can_start=*/true,
                 navigate_if_ready
                     ? "Magican is running. Reconnecting…"
                     : "Magican is running. Click Retry to reconnect.");
      if (navigate_if_ready) {
        NavigateToTarget(target);
      }
      return;
    }
    if (!starting_) {
      PushStatus(/*ready=*/false, /*starting=*/false, /*can_start=*/true,
                 offline_message);
    }
  }

  void OnStartComplete(std::string target, bool ok, std::string message) {
    starting_ = false;
    if (!ok) {
      PushStatus(/*ready=*/false, /*starting=*/false, /*can_start=*/true,
                 message.empty() ? "Could not start Magican." : message);
      return;
    }
    PushStatus(/*ready=*/true, /*starting=*/false, /*can_start=*/true,
               message.empty() ? "Magican started. Reconnecting…" : message);
    ProbeHealth(/*navigate_if_ready=*/true, std::move(target),
                "Magican is not responding on the local port.");
  }

  void PushStatus(bool ready,
                  bool starting,
                  bool can_start,
                  std::string_view message) {
    if (!IsJavascriptAllowed() || !AdmittedFrame()) {
      return;
    }
    base::DictValue dict;
    dict.Set("ready", ready);
    dict.Set("starting", starting);
    dict.Set("canStart", can_start);
    dict.Set("message", message);
    CallJavascriptFunction("offlineStatus", dict);
  }

  void NavigateToTarget(std::string_view target) {
    content::WebContents* contents = web_ui()->GetWebContents();
    if (!contents) {
      return;
    }
    const GURL destination = ResolveOfflineTargetUrl(GetUiOrigin(), target);
    content::NavigationController::LoadURLParams params(destination);
    params.referrer = content::Referrer();
    params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
    params.should_replace_current_entry = true;
    params.force_no_https_upgrade = true;
    contents->GetController().LoadURLWithParams(params);
  }

  bool starting_ = false;
  std::unique_ptr<network::SimpleURLLoader> health_loader_;
  base::WeakPtrFactory<OfflineMessageHandler> weak_factory_{this};
};

}  // namespace

void RegisterStartMagicianHandler(StartMagicianCallback handler) {
  base::AutoLock scoped(HandlerLock());
  HandlerStorage() = std::move(handler);
}

void ClearStartMagicianHandlerForTesting() {
  base::AutoLock scoped(HandlerLock());
  HandlerStorage().Reset();
}

std::optional<std::string> SanitizeOfflineTargetPath(std::string_view raw_path) {
  std::string trimmed(base::TrimWhitespaceASCII(raw_path, base::TRIM_ALL));
  if (trimmed.empty() || trimmed.size() > kMaxOfflineTargetLength ||
      trimmed.front() != '/' || trimmed.starts_with("//") ||
      trimmed.find('\\') != std::string::npos) {
    return std::nullopt;
  }
  for (unsigned char ch : trimmed) {
    if (ch < 0x20 || ch == 0x7f) {
      return std::nullopt;
    }
  }
  // Parse against an inert origin and verify it stays strictly on that origin.
  const GURL base("http://127.0.0.1:3002");
  const GURL candidate = base.Resolve(trimmed);
  if (!candidate.is_valid() ||
      !url::Origin::Create(base).IsSameOriginWith(candidate)) {
    return std::nullopt;
  }
  return std::string(candidate.PathForRequestPiece());
}

GURL BuildOfflinePageUrl(std::string_view target_path) {
  std::optional<std::string> clean = SanitizeOfflineTargetPath(target_path);
  if (!clean) {
    return GURL(kOfflineUrl);
  }
  return GURL(base::StrCat(
      {kOfflineUrl, "?target=", base::EscapeQueryParamValue(*clean, true)}));
}

GURL ResolveOfflineTargetUrl(const GURL& ui_origin,
                             std::string_view raw_target) {
  const GURL base = chrome::IsValidMagicanUiOrigin(ui_origin)
                        ? ui_origin
                        : GURL(kDefaultUiOrigin);
  std::optional<std::string> clean = SanitizeOfflineTargetPath(raw_target);
  const std::string path = clean.value_or(kDefaultTargetPath);
  const GURL resolved = base.Resolve(path);
  if (!resolved.is_valid() ||
      !url::Origin::Create(base).IsSameOriginWith(resolved)) {
    return base.Resolve(kDefaultTargetPath);
  }
  return resolved;
}

bool IsOfflineRecoverableError(int net_error) {
  static constexpr auto kRecoverable = std::to_array<int>({
      net::ERR_CONNECTION_REFUSED,
      net::ERR_CONNECTION_FAILED,
      net::ERR_CONNECTION_RESET,
      net::ERR_CONNECTION_ABORTED,
      net::ERR_TIMED_OUT,
      net::ERR_ADDRESS_UNREACHABLE,
      net::ERR_SOCKET_NOT_CONNECTED,
  });
  return std::ranges::contains(kRecoverable, net_error);
}

bool ShouldInterceptFailedNavigation(const GURL& ui_origin,
                                     const GURL& url,
                                     int net_error) {
  if (!chrome::IsValidMagicanUiOrigin(ui_origin) || !url.is_valid() ||
      !url.SchemeIsHTTPOrHTTPS() || url.has_username() || url.has_password() ||
      url.SchemeIs(content::kChromeUIScheme)) {
    return false;
  }
  if (!url::Origin::Create(ui_origin).IsSameOriginWith(url)) {
    return false;
  }
  return IsOfflineRecoverableError(net_error);
}

bool IsOfflineUiUrl(const GURL& url) {
  return url.is_valid() && url.SchemeIs(content::kChromeUIScheme) &&
         url.host() == kOfflineHost;
}

namespace {

std::string Hex(SkColor color) {
  return base::StringPrintf("#%02x%02x%02x", SkColorGetR(color),
                            SkColorGetG(color), SkColorGetB(color));
}

// The CSS variables the page paints with, from one baked frame row. The mix
// ratios give the card, soft fill and border steps the palette does not store.
std::string ThemeOverrideCss(const theme::FramePalette& palette) {
  const std::string frame = Hex(palette.frame);
  const std::string surface = Hex(palette.surface);
  const std::string text = Hex(palette.text);
  const std::string accent = Hex(palette.accent);
  // Pick the label colour for filled buttons by accent luminance.
  const int luma = (SkColorGetR(palette.accent) * 299 +
                    SkColorGetG(palette.accent) * 587 +
                    SkColorGetB(palette.accent) * 114) / 1000;
  const char* on_accent = luma > 150 ? "#1a1a1a" : "#ffffff";
  return base::StringPrintf(
      "\n:root {\n"
      "  color-scheme: %s;\n"
      "  --bg-base: %s;\n"
      "  --bg-card: %s;\n"
      "  --bg-soft: color-mix(in srgb, %s 90%%, %s);\n"
      "  --border-soft: color-mix(in srgb, %s 88%%, %s);\n"
      "  --border-default: color-mix(in srgb, %s 75%%, %s);\n"
      "  --text-primary: %s;\n"
      "  --text-secondary: color-mix(in srgb, %s 72%%, %s);\n"
      "  --text-on-accent: %s;\n"
      "  --accent-primary: %s;\n"
      "  --accent-fill: %s;\n"
      "  --accent-fill-hover: color-mix(in srgb, %s 85%%, %s);\n"
      "}\n",
      palette.mode == theme::FrameMode::kDark ? "dark" : "light",
      frame.c_str(), surface.c_str(), surface.c_str(), text.c_str(),
      surface.c_str(), text.c_str(), surface.c_str(), text.c_str(),
      text.c_str(), text.c_str(), frame.c_str(), on_accent, accent.c_str(),
      accent.c_str(), accent.c_str(), text.c_str());
}

}  // namespace

std::string ThemedOfflineCss(std::string_view theme_id) {
  const theme::FramePalette* palette =
      theme_id.size() <= theme::kMaxThemeIdLength
          ? theme::FindFramePalette(theme_id)
          : nullptr;
  if (!palette) {
    palette = theme::FindFramePalette(theme::kDefaultThemeId);
  }
  std::string css(kCss);
  if (palette) {
    css += ThemeOverrideCss(*palette);
  }
  return css;
}

std::string_view ResourceForRequestPath(std::string_view request_path) {
  std::string_view path =
      request_path.substr(0, request_path.find_first_of("?#"));
  if (path.starts_with('/')) {
    path.remove_prefix(1);
  }
  return Resource(path);
}

bool IsAllowedOfflineThrottleInitiator(
    bool is_renderer_initiated,
    const std::optional<url::Origin>& initiator_origin,
    const GURL& ui_origin) {
  if (!is_renderer_initiated) {
    return true;
  }
  return chrome::IsValidMagicanUiOrigin(ui_origin) &&
         initiator_origin.has_value() && !initiator_origin->opaque() &&
         initiator_origin->IsSameOriginWith(ui_origin);
}

void MaybeAddNavigationThrottle(content::NavigationThrottleRegistry& registry) {
  if (!base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3)) {
    return;
  }
  content::NavigationHandle& handle = registry.GetNavigationHandle();
  if (!handle.IsInPrimaryMainFrame()) {
    return;
  }
  content::WebContents* contents = handle.GetWebContents();
  if (!contents || !LocalProfile(contents->GetBrowserContext())) {
    return;
  }
  const GURL ui_origin = GetUiOrigin();
  if (!IsAllowedOfflineThrottleInitiator(handle.IsRendererInitiated(),
                                         handle.GetInitiatorOrigin(),
                                         ui_origin)) {
    return;
  }
  const GURL& url = handle.GetURL();
  if (!url.is_valid() || url.SchemeIs(content::kChromeUIScheme) ||
      !url::Origin::Create(ui_origin).IsSameOriginWith(url)) {
    return;
  }
  registry.AddThrottle(std::make_unique<OfflineNavigationThrottle>(registry));
}

OfflineUI::OfflineUI(content::WebUI* web_ui)
    : content::WebUIController(web_ui) {
  Profile* profile = LocalProfile(web_ui->GetWebContents()->GetBrowserContext());
  if (!profile) {
    return;
  }
  auto* source = content::WebUIDataSource::CreateAndAdd(profile, kOfflineHost);
  source->SetRequestFilter(
      base::BindRepeating([](const std::string& path) {
        return !ResourceForRequestPath(path).empty();
      }),
      base::BindRepeating(
          [](base::WeakPtr<Profile> weak_profile, const std::string& path,
             content::WebUIDataSource::GotDataCallback reply) {
            std::string body(ResourceForRequestPath(path));
            // The stylesheet follows the stored Magican theme, not the OS
            // appearance. Read on every request so a theme change shows on
            // the next load.
            if (body == kCss) {
              body = ThemedOfflineCss(
                  weak_profile ? weak_profile->GetPrefs()->GetString(
                                     theme::kThemeIdPref)
                               : std::string());
            }
            std::move(reply).Run(
                base::MakeRefCounted<base::RefCountedString>(std::move(body)));
          },
          profile->GetWeakPtr()));
  using Directive = network::mojom::CSPDirectiveName;
  source->OverrideContentSecurityPolicy(Directive::ScriptSrc,
                                        "script-src 'self';");
  source->OverrideContentSecurityPolicy(Directive::StyleSrc,
                                        "style-src 'self';");
  source->OverrideContentSecurityPolicy(Directive::FontSrc, "font-src 'self';");
  source->OverrideContentSecurityPolicy(Directive::ImgSrc, "img-src 'self';");
  source->OverrideContentSecurityPolicy(Directive::ConnectSrc,
                                        "connect-src 'none';");
  source->OverrideContentSecurityPolicy(Directive::FrameSrc,
                                        "frame-src 'none';");

  web_ui->AddMessageHandler(std::make_unique<OfflineMessageHandler>());
}

OfflineUI::~OfflineUI() = default;

OfflineUIConfig::OfflineUIConfig()
    : DefaultWebUIConfig(content::kChromeUIScheme, kOfflineHost) {}

bool OfflineUIConfig::IsWebUIEnabled(content::BrowserContext* browser_context) {
  return base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3) &&
         LocalProfile(browser_context) != nullptr;
}

}  // namespace magican::offline
