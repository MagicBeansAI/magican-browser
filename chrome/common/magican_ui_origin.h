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
inline constexpr char kMagicanLegacyThreadDocumentPath[] = "/side-panel/thread";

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
