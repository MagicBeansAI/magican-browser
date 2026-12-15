// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_COMMON_MAGICAN_UI_ORIGIN_H_
#define CHROME_COMMON_MAGICAN_UI_ORIGIN_H_

#include <string_view>

#include "base/command_line.h"
#include "base/feature_list.h"
#include "build/build_config.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_features.h"
#include "url/gurl.h"

namespace chrome {

inline constexpr int kMagicianEnginePort = 3002;
inline constexpr char kMagicianEngineOrigin[] = "http://127.0.0.1:3002";
inline constexpr char kPackagedMagicanUiHost[] = "magican-app";
inline constexpr char kPackagedMagicanUiOrigin[] =
    "chrome-untrusted://magican-app";
inline constexpr char kLoomPeekPath[] = "/loom?standalone=1";
inline constexpr char kMagicanLegacyThreadDocumentPath[] = "/side-panel/thread";

// Native app installations have a separate untrusted origin. The host carries
// a 20-byte engine-issued identifier encoded as lowercase hex.
inline bool IsMagicanInstalledAppHost(std::string_view host) {
  constexpr std::string_view kPrefix = "magican-install-";
  return host.size() == kPrefix.size() + 40 && host.starts_with(kPrefix) &&
         host.substr(kPrefix.size()).find_first_not_of("0123456789abcdef") ==
             std::string_view::npos;
}

inline bool IsMagicanInstalledAppUrl(const GURL& url) {
  return url.is_valid() && url.SchemeIs("chrome-untrusted") &&
         IsMagicanInstalledAppHost(url.host()) && !url.has_port() &&
         !url.has_username() && !url.has_password();
}

inline bool IsPackagedMagicanUiUrl(const GURL& url) {
  return url.is_valid() && url.SchemeIs("chrome-untrusted") &&
         url.host() == kPackagedMagicanUiHost && !url.has_port() &&
         !url.has_username() && !url.has_password();
}

// Packaged chat belongs to the Composer floor, leaving the side panel
// available for tools. The native Thread panel document host is retired.
inline bool PackagedMagicanFloorOwnsChat(const GURL& origin) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  return IsPackagedMagicanUiUrl(origin) &&
         base::FeatureList::IsEnabled(features::kMagicanComposerBar);
#else
  return false;
#endif
}

// The development UI serves the same unified surface over HTTP(S) from the
// loopback hostnames: an explicit --magican-ui-dev-url/--magican-ui-origin
// override, or the engine origin where the packaged UI is unavailable. The
// check is host-level; path, query and ref belong to the document, not the
// host. IsValidMagicanUiOrigin() constrains those further for overrides.
inline bool IsMagicanDevUiUrl(const GURL& url) {
  return url.is_valid() && url.SchemeIsHTTPOrHTTPS() &&
         (url.host() == "127.0.0.1" || url.host() == "localhost") &&
         url.EffectiveIntPort() > 0 && !url.has_username() &&
         !url.has_password();
}

// Chat belongs to the Composer floor on every host the bar reaches: the
// packaged app and the development origin. Where the bar is switched off
// (or the platform has no bar), the floor cannot own chat.
//
// AU2.composer.77: the packaged bar-off retirement is deferred, not
// dropped. BrowserView constructs the Composer only while
// kMagicanComposerBar is enabled (chrome/browser/ui/views/frame/
// browser_view.cc), so a packaged window with the flag off has no live
// bar to receive chat: claiming the floor there would leave capture and
// reply routes refusing and toasting with no composer behind them. The
// side panel is a tools surface on every host — it refuses chat routes
// regardless of this gate (IsAllowedPanelNavigationUrl,
// magican_side_panel_coordinator.cc) — so a bar-off window's only chat
// surface is the full Chat page in a normal tab, which keeps its in-page
// composer while no live bar owns reply. Custody stays there until the app
// builds the Composer regardless of the flag; drop the packaged gate here
// then.
inline bool MagicanFloorOwnsChat(const GURL& url) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  return base::FeatureList::IsEnabled(features::kMagicanComposerBar) &&
         (IsPackagedMagicanUiUrl(url) || IsMagicanDevUiUrl(url));
#else
  return false;
#endif
}

// The Magican display alias and UI policy accept an explicit HTTP(S) origin
// on these two hostnames. Callers decide whether an absent override falls
// back to the display alias or to the selected engine.
inline bool IsValidMagicanUiOrigin(const GURL& origin) {
  return origin.is_valid() && origin.SchemeIsHTTPOrHTTPS() &&
         (origin.host() == "127.0.0.1" || origin.host() == "localhost") &&
         origin.EffectiveIntPort() > 0 && !origin.has_username() &&
         !origin.has_password() && origin.path() == "/" &&
         !origin.has_query() && !origin.has_ref();
}

inline GURL ResolveMagicanUiOrigin(std::string_view override_url,
                                   bool allow_preview) {
  const GURL origin(override_url);
  if (allow_preview && IsValidMagicanUiOrigin(origin)) {
    return origin;
  }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  return GURL(kPackagedMagicanUiOrigin);
#else
  return GURL(kMagicianEngineOrigin);
#endif
}

inline GURL ResolveMagicanUiOrigin(std::string_view override_url) {
#if defined(OFFICIAL_BUILD)
  return ResolveMagicanUiOrigin(override_url, false);
#else
  return ResolveMagicanUiOrigin(override_url, true);
#endif
}

inline GURL GetMagicanUiOrigin() {
  const auto* command_line = base::CommandLine::ForCurrentProcess();
  const auto preview =
      command_line->GetSwitchValueASCII(switches::kMagicanUiDevUrl);
  return ResolveMagicanUiOrigin(
      preview.empty()
          ? command_line->GetSwitchValueASCII(switches::kMagicanUiOrigin)
          : preview);
}

}  // namespace chrome

#endif  // CHROME_COMMON_MAGICAN_UI_ORIGIN_H_
