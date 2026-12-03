// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OFFLINE_OFFLINE_UI_H_
#define CHROME_BROWSER_MAGICAN_OFFLINE_OFFLINE_UI_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "content/public/browser/web_ui_controller.h"
#include "content/public/browser/webui_config.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace content {
class BrowserContext;
class NavigationThrottleRegistry;
}  // namespace content

namespace magican::offline {

inline constexpr char kOfflineHost[] = "magican-offline";
inline constexpr char kOfflineUrl[] = "chrome://magican-offline/";
inline constexpr size_t kMaxOfflineTargetLength = 4096;

// Invoked when the user activates "Start Magician" on chrome://magican-offline/.
// P2-02's runtime lifecycle owner registers this once integrated; until then,
// or if absent in tests, the page probes /health and guides manual start.
using StartMagicianCallback = base::RepeatingCallback<void(
    base::OnceCallback<void(bool ok, std::string message)>)>;

void RegisterStartMagicianHandler(StartMagicianCallback handler);
void ClearStartMagicianHandlerForTesting();

// Validates a relative UI path (starting with '/', no scheme/backslash/control
// chars or '//' prefix). Returns nullopt when invalid.
std::optional<std::string> SanitizeOfflineTargetPath(std::string_view raw_path);

// Builds chrome://magican-offline/?target=<escaped> when `target_path` is a
// valid relative UI path, or chrome://magican-offline/ otherwise.
GURL BuildOfflinePageUrl(std::string_view target_path);

// Resolves `raw_target` onto validated `ui_origin` (defaulting to
// http://127.0.0.1:3002), falling back to /feed when `raw_target` is empty or
// invalid.
GURL ResolveOfflineTargetUrl(const GURL& ui_origin,
                             std::string_view raw_target);

// True when `net_error` represents an unreachable local Magician server.
bool IsOfflineRecoverableError(int net_error);

// True when a failed main-frame HTTP(S) load onto validated `ui_origin` should
// display chrome://magican-offline/ instead of the raw network error page.
bool ShouldInterceptFailedNavigation(const GURL& ui_origin,
                                     const GURL& url,
                                     int net_error);

// True for chrome://magican-offline URLs.
bool IsOfflineUiUrl(const GURL& url);

// Resolves a WebUI resource request path (stripping query and fragment) to a
// bundled resource body, or empty when no asset matches.
std::string_view ResourceForRequestPath(std::string_view request_path);

// The offline stylesheet painted from the baked frame palette for `theme_id`
// (the profile's `magican.theme_id`), with the palette's own light or dark
// mode. An unknown or oversized id falls back to the default theme.
std::string ThemedOfflineCss(std::string_view theme_id);

// True when `MaybeAddNavigationThrottle` should arm the offline fallback
// throttle: browser-initiated navigations, or renderer-initiated navigations
// whose initiator is same-origin with validated `ui_origin`.
bool IsAllowedOfflineThrottleInitiator(
    bool is_renderer_initiated,
    const std::optional<url::Origin>& initiator_origin,
    const GURL& ui_origin);

// Attaches the navigation throttle that replaces connection-refused/failed loads
// onto the Magician UI origin with chrome://magican-offline/ when
// kMagicanPhase3 is enabled in a regular profile.
void MaybeAddNavigationThrottle(content::NavigationThrottleRegistry& registry);

class OfflineUI : public content::WebUIController {
 public:
  explicit OfflineUI(content::WebUI* web_ui);
  OfflineUI(const OfflineUI&) = delete;
  OfflineUI& operator=(const OfflineUI&) = delete;
  ~OfflineUI() override;
};

class OfflineUIConfig final : public content::DefaultWebUIConfig<OfflineUI> {
 public:
  OfflineUIConfig();
  bool IsWebUIEnabled(content::BrowserContext* browser_context) override;
};

}  // namespace magican::offline

#endif  // CHROME_BROWSER_MAGICAN_OFFLINE_OFFLINE_UI_H_
