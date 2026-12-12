// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_RENDERER_MAGICAN_THREAD_ADMISSION_H_
#define CHROME_RENDERER_MAGICAN_THREAD_ADMISSION_H_

#include "build/build_config.h"
#include "chrome/common/magican_ui_origin.h"
#include "url/gurl.h"

namespace magican {

inline constexpr char kThreadDocumentPath[] = "/thread";

// The JS bridge is for the admitted Thread document only: an HTTP(S) page
// whose path is exactly /thread, or chrome-untrusted://magican-app/thread.
// No other chrome-untrusted page qualifies.
inline bool IsAdmittedThreadDocument(const GURL& url) {
  if (!url.is_valid() || url.has_username() || url.has_password() ||
      url.path() != kThreadDocumentPath) {
    return false;
  }
  return url.SchemeIsHTTPOrHTTPS() || chrome::IsPackagedMagicanUiUrl(url);
}

// These match the RenderFrameCreated guards. A platform that constructs a
// binding the flag leaves out fails the static_assert beside that constructor.
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
inline constexpr bool kInstallThreadBindings = true;
#else
inline constexpr bool kInstallThreadBindings = false;
#endif

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
// The Linux renderer exposes only Drop through this binding.
inline constexpr bool kInstallSettingsBindings = true;
#else
inline constexpr bool kInstallSettingsBindings = false;
#endif

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
inline constexpr bool kInstallThemeBindings = true;
#else
inline constexpr bool kInstallThemeBindings = false;
#endif

}  // namespace magican

#endif  // CHROME_RENDERER_MAGICAN_THREAD_ADMISSION_H_
